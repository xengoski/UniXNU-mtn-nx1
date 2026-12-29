// SPDX-License-Identifier: BSD-2-Clause
// Standalone Linux/Android helper for Honor X9d (MTN-NX1) non-destructive bare-metal iOS storage.
//   prep   <path> <size_bytes>  : create file with FS_NOCOMP_FL + F2FS_IOC_SET_PIN_FILE=1, verify no FS_ENCRYPT_FL, fallocate
//   fiemap <path> <out_bin>     : fsync, verify contiguous/unencoded/4K-aligned extents, emit EXTMAP01 binary
#define _GNU_SOURCE
#include <errno.h>
#include <fcntl.h>
#include <linux/fiemap.h>
#include <linux/fs.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/ioctl.h>
#include <sys/stat.h>
#include <sys/types.h>
#include <unistd.h>

#ifndef FS_NOCOMP_FL
#define FS_NOCOMP_FL 0x00000400
#endif
#ifndef FS_COMPR_FL
#define FS_COMPR_FL 0x00000004
#endif
#ifndef FS_ENCRYPT_FL
#define FS_ENCRYPT_FL 0x00000800
#endif
#ifndef F2FS_IOC_SET_PIN_FILE
#define F2FS_IOC_SET_PIN_FILE _IOW(0xf5, 13, uint32_t)
#endif
#ifndef F2FS_IOC_GET_PIN_FILE
#define F2FS_IOC_GET_PIN_FILE _IOR(0xf5, 14, uint32_t)
#endif

struct __attribute__((packed)) ExtMapHeader {
    char magic[8];
    uint32_t count;
    uint32_t cci_hint;
};

struct __attribute__((packed)) ExtMapEntry {
    uint64_t logical_lba;
    uint64_t phys_rel_lba;
    uint64_t blocks;
};

static int cmd_prep(const char *path, uint64_t size) {
    if (size == 0 || (size & 4095ULL)) {
        fprintf(stderr, "ERROR: size must be nonzero and 4096-byte aligned (got %llu)\n", (unsigned long long)size);
        return 1;
    }
    int fd = open(path, O_RDWR | O_CREAT | O_TRUNC, 0600);
    if (fd < 0) {
        fprintf(stderr, "ERROR: open(%s): %s\n", path, strerror(errno));
        return 1;
    }

    int flags = 0;
    if (ioctl(fd, FS_IOC_GETFLAGS, &flags) != 0) {
        fprintf(stderr, "ERROR: FS_IOC_GETFLAGS: %s\n", strerror(errno));
        close(fd);
        return 1;
    }
    printf("Initial inode flags: 0x%08x (ENCRYPT=%d COMPR=%d NOCOMP=%d)\n",
           flags, !!(flags & FS_ENCRYPT_FL), !!(flags & FS_COMPR_FL), !!(flags & FS_NOCOMP_FL));
    if (flags & FS_ENCRYPT_FL) {
        fprintf(stderr, "FATAL: file has FS_ENCRYPT_FL (FBE per-file encryption)! Refusing to continue.\n");
        close(fd);
        return 2;
    }

    int new_flags = (flags & ~FS_COMPR_FL) | FS_NOCOMP_FL;
    if (ioctl(fd, FS_IOC_SETFLAGS, &new_flags) != 0) {
        fprintf(stderr, "WARN: FS_IOC_SETFLAGS(NOCOMP): %s (continuing to verify)\n", strerror(errno));
    }

    uint32_t pin = 1;
    if (ioctl(fd, F2FS_IOC_SET_PIN_FILE, &pin) != 0) {
        fprintf(stderr, "ERROR: F2FS_IOC_SET_PIN_FILE(1): %s\n", strerror(errno));
        close(fd);
        return 3;
    }

    if (fallocate(fd, 0, 0, (off_t)size) != 0) {
        fprintf(stderr, "ERROR: fallocate(%llu): %s\n", (unsigned long long)size, strerror(errno));
        close(fd);
        return 4;
    }
    if (fsync(fd) != 0) {
        fprintf(stderr, "ERROR: fsync: %s\n", strerror(errno));
        close(fd);
        return 5;
    }

    flags = 0;
    ioctl(fd, FS_IOC_GETFLAGS, &flags);
    uint32_t pin_check = 0;
    ioctl(fd, F2FS_IOC_GET_PIN_FILE, &pin_check);
    printf("Prepared %s (%llu bytes): flags=0x%08x (ENCRYPT=%d COMPR=%d NOCOMP=%d) PIN_GC_FAILURES=%u\n",
           path, (unsigned long long)size, flags,
           !!(flags & FS_ENCRYPT_FL), !!(flags & FS_COMPR_FL), !!(flags & FS_NOCOMP_FL), pin_check);
    close(fd);
    if ((flags & FS_ENCRYPT_FL) || (flags & FS_COMPR_FL)) {
        fprintf(stderr, "ERROR: post-prep verification failed\n");
        return 6;
    }
    return 0;
}

static int cmd_fiemap(const char *path, const char *out_path, uint64_t part_bytes) {
    int fd = open(path, O_RDONLY);
    if (fd < 0) {
        fprintf(stderr, "ERROR: open(%s): %s\n", path, strerror(errno));
        return 1;
    }
    fsync(fd);

    struct stat st;
    if (fstat(fd, &st) != 0) {
        fprintf(stderr, "ERROR: fstat: %s\n", strerror(errno));
        close(fd);
        return 1;
    }
    uint64_t file_size = (uint64_t)st.st_size;
    if (file_size == 0 || (file_size & 4095ULL)) {
        fprintf(stderr, "ERROR: file size %llu not nonzero 4K-aligned\n", (unsigned long long)file_size);
        close(fd);
        return 1;
    }

    int flags = 0;
    if (ioctl(fd, FS_IOC_GETFLAGS, &flags) == 0) {
        printf("Inode flags: 0x%08x (ENCRYPT=%d COMPR=%d NOCOMP=%d)\n",
               flags, !!(flags & FS_ENCRYPT_FL), !!(flags & FS_COMPR_FL), !!(flags & FS_NOCOMP_FL));
        if (flags & (FS_ENCRYPT_FL | FS_COMPR_FL)) {
            fprintf(stderr, "FATAL: file is FBE-encrypted or compressed!\n");
            close(fd);
            return 2;
        }
    }
    uint32_t pin = 0;
    if (ioctl(fd, F2FS_IOC_GET_PIN_FILE, &pin) == 0) {
        printf("F2FS pin state: %u\n", pin);
    }

    const size_t cap = 4096;
    struct ExtMapEntry *entries = (struct ExtMapEntry *)calloc(cap, sizeof(*entries));
    if (!entries) {
        close(fd);
        return 1;
    }

    uint32_t count = 0;
    uint64_t cur = 0;
    const uint32_t bad_mask = FIEMAP_EXTENT_ENCODED | FIEMAP_EXTENT_DELALLOC |
                              FIEMAP_EXTENT_UNWRITTEN | FIEMAP_EXTENT_UNKNOWN |
                              FIEMAP_EXTENT_NOT_ALIGNED | FIEMAP_EXTENT_DATA_INLINE |
                              FIEMAP_EXTENT_DATA_TAIL;
    const size_t batch = 256;
    size_t fm_size = sizeof(struct fiemap) + batch * sizeof(struct fiemap_extent);
    struct fiemap *fm = (struct fiemap *)calloc(1, fm_size);
    if (!fm) {
        free(entries);
        close(fd);
        return 1;
    }

    while (cur < file_size) {
        memset(fm, 0, fm_size);
        fm->fm_start = cur;
        fm->fm_length = file_size - cur;
        fm->fm_flags = FIEMAP_FLAG_SYNC;
        fm->fm_extent_count = batch;
        if (ioctl(fd, FS_IOC_FIEMAP, fm) != 0) {
            fprintf(stderr, "ERROR: FS_IOC_FIEMAP at %llu: %s\n", (unsigned long long)cur, strerror(errno));
            free(fm); free(entries); close(fd);
            return 3;
        }
        if (fm->fm_mapped_extents == 0) {
            fprintf(stderr, "ERROR: hole at logical offset %llu\n", (unsigned long long)cur);
            free(fm); free(entries); close(fd);
            return 4;
        }
        for (uint32_t i = 0; i < fm->fm_mapped_extents; i++) {
            const struct fiemap_extent *e = &fm->fm_extents[i];
            if (e->fe_flags & bad_mask) {
                fprintf(stderr, "ERROR: bad extent flags 0x%x at logical=%llu phys=%llu len=%llu\n",
                        e->fe_flags, (unsigned long long)e->fe_logical,
                        (unsigned long long)e->fe_physical, (unsigned long long)e->fe_length);
                free(fm); free(entries); close(fd);
                return 5;
            }
            if ((e->fe_logical & 4095ULL) || (e->fe_physical & 4095ULL) || (e->fe_length & 4095ULL) || e->fe_length == 0) {
                fprintf(stderr, "ERROR: unaligned extent logical=%llu phys=%llu len=%llu\n",
                        (unsigned long long)e->fe_logical, (unsigned long long)e->fe_physical, (unsigned long long)e->fe_length);
                free(fm); free(entries); close(fd);
                return 6;
            }
            if (e->fe_logical != cur) {
                fprintf(stderr, "ERROR: non-contiguous logical offset: got %llu expected %llu\n",
                        (unsigned long long)e->fe_logical, (unsigned long long)cur);
                free(fm); free(entries); close(fd);
                return 7;
            }
            if (part_bytes && (e->fe_physical > part_bytes || e->fe_length > part_bytes - e->fe_physical)) {
                fprintf(stderr, "ERROR: physical extent past partition end: phys=%llu len=%llu part=%llu\n",
                        (unsigned long long)e->fe_physical, (unsigned long long)e->fe_length, (unsigned long long)part_bytes);
                free(fm); free(entries); close(fd);
                return 8;
            }
            // Merge adjacent physically contiguous extents
            uint64_t l_lba = e->fe_logical / 4096ULL;
            uint64_t p_lba = e->fe_physical / 4096ULL;
            uint64_t blks  = e->fe_length / 4096ULL;
            if (count > 0 &&
                entries[count - 1].logical_lba + entries[count - 1].blocks == l_lba &&
                entries[count - 1].phys_rel_lba + entries[count - 1].blocks == p_lba) {
                entries[count - 1].blocks += blks;
            } else {
                if (count >= cap) {
                    fprintf(stderr, "ERROR: > %zu extents (fragmented)\n", cap);
                    free(fm); free(entries); close(fd);
                    return 9;
                }
                entries[count].logical_lba = l_lba;
                entries[count].phys_rel_lba = p_lba;
                entries[count].blocks = blks;
                count++;
            }
            cur = e->fe_logical + e->fe_length;
            if (cur >= file_size) break;
            if (e->fe_flags & FIEMAP_EXTENT_LAST) break;
        }
    }
    free(fm);
    close(fd);

    int out = open(out_path, O_WRONLY | O_CREAT | O_TRUNC, 0644);
    if (out < 0) {
        fprintf(stderr, "ERROR: open(%s): %s\n", out_path, strerror(errno));
        free(entries);
        return 1;
    }
    struct ExtMapHeader hdr;
    memcpy(hdr.magic, "EXTMAP01", 8);
    hdr.count = count;
    hdr.cci_hint = 0xffffffffU;
    if (write(out, &hdr, sizeof(hdr)) != (ssize_t)sizeof(hdr) ||
        write(out, entries, (size_t)count * sizeof(*entries)) != (ssize_t)((size_t)count * sizeof(*entries))) {
        fprintf(stderr, "ERROR: write failed\n");
        close(out); free(entries);
        return 1;
    }
    close(out);
    printf("PASS: wrote EXTMAP01 %s: %u extents covering %llu bytes (%llu 4K blocks)\n",
           out_path, count, (unsigned long long)file_size, (unsigned long long)(file_size / 4096ULL));
    for (uint32_t i = 0; i < count && i < 16; i++) {
        printf("  ext[%u]: log=0x%llx phys_rel=0x%llx blocks=%llu (%llu MiB)\n",
               i, (unsigned long long)entries[i].logical_lba, (unsigned long long)entries[i].phys_rel_lba,
               (unsigned long long)entries[i].blocks, (unsigned long long)(entries[i].blocks / 256ULL));
    }
    if (count > 16) printf("  ... (%u more extents)\n", count - 16);
    free(entries);
    return 0;
}

int main(int argc, char **argv) {
    if (argc == 4 && strcmp(argv[1], "prep") == 0) {
        return cmd_prep(argv[2], strtoull(argv[3], NULL, 0));
    }
    if ((argc == 4 || argc == 5) && strcmp(argv[1], "fiemap") == 0) {
        uint64_t part = argc == 5 ? strtoull(argv[4], NULL, 0) : 0;
        return cmd_fiemap(argv[2], argv[3], part);
    }
    fprintf(stderr, "Usage:\n  %s prep <path> <size_bytes>\n  %s fiemap <path> <out_bin> [part_bytes]\n", argv[0], argv[0]);
    return 1;
}
