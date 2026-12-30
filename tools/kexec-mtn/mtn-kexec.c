#define _GNU_SOURCE
#include <errno.h>
#include <fcntl.h>
#include <sched.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/mman.h>
#include <sys/stat.h>
#include <sys/syscall.h>
#include <unistd.h>

#ifndef __NR_finit_module
#define __NR_finit_module 273
#endif

static unsigned long parse_kallsyms(const char *name) {
    FILE *f = fopen("/proc/kallsyms", "r");
    if (!f) return 0;
    char line[256];
    unsigned long addr = 0;
    char type;
    char sym[256];
    while (fgets(line, sizeof(line), f)) {
        if (sscanf(line, "%lx %c %255s", &addr, &type, sym) == 3) {
            if (strcmp(sym, name) == 0) {
                fclose(f);
                return addr;
            }
        }
    }
    fclose(f);
    return 0;
}

static void touch_pages(const void *ptr, size_t len) {
    const unsigned char *p = (const unsigned char *)ptr;
    volatile unsigned char sink;
    for (size_t i = 0; i < len; i += 4096) {
        sink = p[i];
    }
    (void)sink;
}

static void write_sysfs(const char *path, const char *val) {
    int fd = open(path, O_WRONLY);
    if (fd < 0) return;
    ssize_t unused = write(fd, val, strlen(val));
    (void)unused;
    close(fd);
}

static int wlan0_is_up(void) {
    int fd = open("/sys/class/net/wlan0/operstate", O_RDONLY);
    if (fd < 0) return 0;
    char buf[32];
    ssize_t n = read(fd, buf, sizeof(buf) - 1);
    close(fd);
    if (n <= 0) return 0;
    buf[n] = '\0';
    return (strncmp(buf, "up", 2) == 0);
}

static int backlight_is_off(void) {
    int fd = open("/sys/class/backlight/panel0-backlight/actual_brightness", O_RDONLY);
    if (fd < 0) return 0;
    char buf[32];
    ssize_t n = read(fd, buf, sizeof(buf) - 1);
    close(fd);
    if (n <= 0) return 0;
    buf[n] = '\0';
    return (buf[0] == '0' && (n == 1 || buf[1] == '\n' || buf[1] == '\r'));
}

static int write_cpu_online(int cpu, const char *val) {
    char path[64];
    snprintf(path, sizeof(path), "/sys/devices/system/cpu/cpu%d/online", cpu);
    int fd = open(path, O_WRONLY);
    if (fd < 0) return -1;
    int ret = write(fd, val, strlen(val));
    close(fd);
    return ret;
}

static void print_cpu_online(void) {
    int fd = open("/sys/devices/system/cpu/online", O_RDONLY);
    if (fd < 0) return;
    char buf[256];
    ssize_t n = read(fd, buf, sizeof(buf) - 1);
    close(fd);
    if (n > 0) {
        buf[n] = '\0';
        printf("online: %s", buf);
    }
}

int main(int argc, char **argv) {
    int dry_run = 0;
    int stage = 3;
    int blank_display = 0;
    char *img_path = NULL;
    char *dtb_path = NULL;

    for (int i = 1; i < argc; i++) {
        if (strcmp(argv[i], "--dry-run") == 0) {
            dry_run = 1;
        } else if (strcmp(argv[i], "--blank-display") == 0) {
            blank_display = 1;
        } else if (strcmp(argv[i], "--stage") == 0 && i + 1 < argc) {
            stage = atoi(argv[++i]);
            if (stage < 1 || stage > 3) {
                fprintf(stderr, "Invalid --stage value (must be 1, 2, or 3)\n");
                return 1;
            }
        } else if (!img_path) {
            img_path = argv[i];
        } else if (!dtb_path) {
            dtb_path = argv[i];
        } else {
            fprintf(stderr, "Usage: %s [--dry-run] [--blank-display] [--stage 1|2|3] <Image> <dtb>\n", argv[0]);
            return 1;
        }
    }

    if (!img_path || !dtb_path) {
        fprintf(stderr, "Usage: %s [--dry-run] [--blank-display] [--stage 1|2|3] <Image> <dtb>\n", argv[0]);
        return 1;
    }

    unsigned mode = 0;
    if (dry_run) {
        mode = 1;
    } else if (stage == 1) {
        mode = 2;
    } else if (stage == 2) {
        mode = 3;
    } else {
        mode = 0;
    }

    int img_fd = open(img_path, O_RDONLY);
    if (img_fd < 0) {
        perror("open Image");
        return 1;
    }
    struct stat img_st;
    if (fstat(img_fd, &img_st) < 0) {
        perror("fstat Image");
        return 1;
    }
    size_t img_len = img_st.st_size;
    void *img = mmap(NULL, img_len, PROT_READ, MAP_PRIVATE, img_fd, 0);
    if (img == MAP_FAILED) {
        perror("mmap Image");
        return 1;
    }
    close(img_fd);

    int dtb_fd = open(dtb_path, O_RDONLY);
    if (dtb_fd < 0) {
        perror("open dtb");
        return 1;
    }
    struct stat dtb_st;
    if (fstat(dtb_fd, &dtb_st) < 0) {
        perror("fstat dtb");
        return 1;
    }
    size_t dtb_len = dtb_st.st_size;
    void *dtb = mmap(NULL, dtb_len, PROT_READ, MAP_PRIVATE, dtb_fd, 0);
    if (dtb == MAP_FAILED) {
        perror("mmap dtb");
        return 1;
    }
    close(dtb_fd);

    touch_pages(img, img_len);
    touch_pages(dtb, dtb_len);

    if (img_len <= 64 || img_len > 0x0F000000UL) {
        fprintf(stderr, "Invalid Image length: %zu\n", img_len);
        return 1;
    }
    unsigned char *img_bytes = (unsigned char *)img;
    if (img_bytes[56] != 'A' || img_bytes[57] != 'R' || img_bytes[58] != 'M' || img_bytes[59] != 'd') {
        fprintf(stderr, "Image magic mismatch at offset 56\n");
        return 1;
    }

    if (dtb_len <= 40 || dtb_len > 0x00F00000UL) {
        fprintf(stderr, "Invalid dtb length: %zu\n", dtb_len);
        return 1;
    }
    unsigned char *dtb_bytes = (unsigned char *)dtb;
    if (dtb_bytes[0] != 0xd0 || dtb_bytes[1] != 0x0d || dtb_bytes[2] != 0xfe || dtb_bytes[3] != 0xed) {
        fprintf(stderr, "DTB magic mismatch\n");
        return 1;
    }

    unsigned long smp_stop = parse_kallsyms("smp_send_stop");

    if (!dry_run) {
        if (system("/data/local/tmp/unixnu/pre-handoff.sh") != 0) {
            fprintf(stderr, "pre-handoff.sh failed\n");
            return 1;
        }

        // Disable radios cleanly via Android framework so Wi-Fi/BT/data halt DMA gracefully.
        (void)system("svc wifi disable >/dev/null 2>&1 || true");
        (void)system("svc bluetooth disable >/dev/null 2>&1 || true");
        (void)system("svc data disable >/dev/null 2>&1 || true");
        for (int i = 0; i < 25 && wlan0_is_up(); i++) {
            usleep(100000);
        }

        // Stop camera/media/audio userspace services (best-effort).
        (void)system("stop cameraserver >/dev/null 2>&1 || true");
        (void)system("stop vendor.camera-provider >/dev/null 2>&1 || true");
        (void)system("stop media >/dev/null 2>&1 || true");
        (void)system("stop audioserver >/dev/null 2>&1 || true");

        if (blank_display) {
            (void)system("input keyevent 223 >/dev/null 2>&1 || true");
            for (int i = 0; i < 20 && !backlight_is_off(); i++) {
                usleep(100000);
            }
            (void)system("stop surfaceflinger >/dev/null 2>&1 || true");
            usleep(200000);
        }

        // Allow Adreno kgsl-3d0 (idle_timer = 80 ms) to enter SLUMBER with zero GPU DMA.
        usleep(300000);

        // Disable Gunyah virtual apps watchdog before halting secondary CPUs.
        write_sysfs("/sys/devices/platform/hypervisor/hypervisor:qcom,gh-watchdog/disable", "1");

        // Disable core_ctl so all secondary CPUs can be taken offline cleanly.
        const int ctl_cpus[] = {0, 4, 7};
        for (size_t i = 0; i < sizeof(ctl_cpus) / sizeof(ctl_cpus[0]); i++) {
            char path[128];
            snprintf(path, sizeof(path), "/sys/devices/system/cpu/cpu%d/core_ctl/enable", ctl_cpus[i]);
            write_sysfs(path, "0");
            snprintf(path, sizeof(path), "/sys/devices/system/cpu/cpu%d/core_ctl/min_cpus", ctl_cpus[i]);
            write_sysfs(path, "0");
        }

        cpu_set_t set;
        CPU_ZERO(&set);
        CPU_SET(0, &set);
        if (sched_setaffinity(0, sizeof(set), &set) < 0) {
            perror("sched_setaffinity");
            return 1;
        }

        for (int pass = 0; pass < 3; pass++) {
            for (int cpu = 1; cpu <= 7; cpu++) {
                write_cpu_online(cpu, "0");
            }
            usleep(50000);
        }

        usleep(50000);
        print_cpu_online();
        fflush(stdout);
    }

    const char *ko_path = getenv("MTN_KO");
    if (!ko_path || !*ko_path) {
        ko_path = "/data/local/tmp/unixnu/kexec_mtn.ko";
    }
    int ko_fd = open(ko_path, O_RDONLY | O_CLOEXEC);
    if (ko_fd < 0) {
        perror("open kexec_mtn.ko");
        return 1;
    }

    char param[512];
    snprintf(param, sizeof(param),
             "cfg=%lx,%lx,%lx,%lx,%lx,%u",
             (unsigned long)(uintptr_t)img,
             (unsigned long)img_len,
             (unsigned long)(uintptr_t)dtb,
             (unsigned long)dtb_len,
             (unsigned long)smp_stop,
             mode);

    if (!dry_run) {
        fflush(stdout);
        sync();
        // Detach USB gadget right before handover so dwc3 stops issuing DMA.
        write_sysfs("/config/usb_gadget/g1/UDC", "");
        usleep(50000);
    }

    long ret = syscall(__NR_finit_module, ko_fd, param, 0);
    close(ko_fd);

    if (dry_run) {
        if (ret == -1 && errno == ECANCELED) {
            puts("DRY-RUN PASS");
            return 0;
        }
        fprintf(stderr, "dry-run finit_module: %s\n", strerror(errno));
        return 1;
    }

    if (ret < 0) {
        perror("finit_module");
        return 1;
    }
    return 0;
}
