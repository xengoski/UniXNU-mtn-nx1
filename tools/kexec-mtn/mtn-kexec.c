#define _GNU_SOURCE
#include <errno.h>
#include <fcntl.h>
#include <sched.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <drm/drm.h>
#include <drm/drm_fourcc.h>
#include <drm/drm_mode.h>
#include <sys/ioctl.h>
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
    int fd = open("/sys/class/backlight/panel0-backlight/brightness", O_RDONLY);
    if (fd < 0) return 0;
    char buf[32];
    ssize_t n = read(fd, buf, sizeof(buf) - 1);
    close(fd);
    if (n <= 0) return 0;
    buf[n] = '\0';
    return (buf[0] == '0' && (n == 1 || buf[1] == '\n' || buf[1] == '\r'));
}

static int setup_linear_drm(void) {
    if (backlight_is_off()) {
        (void)system("input keyevent 224 >/dev/null 2>&1 || true");
        usleep(500000);
    }

    (void)system("stop surfaceflinger >/dev/null 2>&1 || true");
    (void)system("stop vendor.qti.hardware.display.composer >/dev/null 2>&1 || true");
    (void)system("stop hal_hndisplayengine_default >/dev/null 2>&1 || true");
    (void)system("stop display-hal >/dev/null 2>&1 || true");
    usleep(400000);

    int fd = open("/dev/dri/card0", O_RDWR | O_CLOEXEC);
    if (fd < 0) {
        perror("open /dev/dri/card0");
        goto restart_ui;
    }
    if (ioctl(fd, DRM_IOCTL_SET_MASTER, 0) < 0) {
        perror("DRM_IOCTL_SET_MASTER (warning)");
    }

    struct drm_mode_card_res res;
    memset(&res, 0, sizeof(res));
    if (ioctl(fd, DRM_IOCTL_MODE_GETRESOURCES, &res) < 0) {
        perror("DRM_IOCTL_MODE_GETRESOURCES (count)");
        goto fail_close;
    }
    if (res.count_connectors == 0 || res.count_crtcs == 0) {
        fprintf(stderr, "DRM: no connectors or CRTCs\n");
        goto fail_close;
    }

    uint32_t *fb_ids = res.count_fbs ? calloc(res.count_fbs, sizeof(uint32_t)) : NULL;
    uint32_t *crtc_ids = calloc(res.count_crtcs, sizeof(uint32_t));
    uint32_t *conn_ids = calloc(res.count_connectors, sizeof(uint32_t));
    uint32_t *enc_ids = res.count_encoders ? calloc(res.count_encoders, sizeof(uint32_t)) : NULL;
    if (!crtc_ids || !conn_ids) {
        fprintf(stderr, "DRM: alloc resources failed\n");
        free(fb_ids); free(crtc_ids); free(conn_ids); free(enc_ids);
        goto fail_close;
    }
    res.fb_id_ptr = (uintptr_t)fb_ids;
    res.crtc_id_ptr = (uintptr_t)crtc_ids;
    res.connector_id_ptr = (uintptr_t)conn_ids;
    res.encoder_id_ptr = (uintptr_t)enc_ids;
    if (ioctl(fd, DRM_IOCTL_MODE_GETRESOURCES, &res) < 0) {
        perror("DRM_IOCTL_MODE_GETRESOURCES (data)");
        free(fb_ids); free(crtc_ids); free(conn_ids); free(enc_ids);
        goto fail_close;
    }

    uint32_t chosen_conn = 0;
    uint32_t chosen_enc = 0;
    struct drm_mode_modeinfo chosen_mode;
    memset(&chosen_mode, 0, sizeof(chosen_mode));
    int found_dsi = 0;
    int found_any = 0;

    for (uint32_t i = 0; i < res.count_connectors; i++) {
        struct drm_mode_get_connector conn;
        memset(&conn, 0, sizeof(conn));
        conn.connector_id = conn_ids[i];
        if (ioctl(fd, DRM_IOCTL_MODE_GETCONNECTOR, &conn) < 0) continue;
        if (conn.connection != 1 || conn.count_modes == 0) continue;

        struct drm_mode_modeinfo *modes = calloc(conn.count_modes, sizeof(*modes));
        uint32_t *c_encs = conn.count_encoders ? calloc(conn.count_encoders, sizeof(uint32_t)) : NULL;
        uint32_t *props = conn.count_props ? calloc(conn.count_props, sizeof(uint32_t)) : NULL;
        uint64_t *prop_vals = conn.count_props ? calloc(conn.count_props, sizeof(uint64_t)) : NULL;
        if (!modes) {
            free(c_encs); free(props); free(prop_vals);
            continue;
        }
        conn.modes_ptr = (uintptr_t)modes;
        conn.encoders_ptr = (uintptr_t)c_encs;
        conn.props_ptr = (uintptr_t)props;
        conn.prop_values_ptr = (uintptr_t)prop_vals;
        if (ioctl(fd, DRM_IOCTL_MODE_GETCONNECTOR, &conn) == 0 && conn.count_modes > 0) {
            int is_dsi = (conn.connector_type == DRM_MODE_CONNECTOR_DSI);
            if (!found_any || (is_dsi && !found_dsi)) {
                struct drm_mode_modeinfo best = modes[0];
                int best_score = 0;
                for (uint32_t m = 0; m < conn.count_modes; m++) {
                    int score = 0;
                    if (modes[m].hdisplay == 1200 && modes[m].vdisplay == 2640) {
                        score = (modes[m].vrefresh == 60) ? 3 : 2;
                    }
                    if (score > best_score) {
                        best_score = score;
                        best = modes[m];
                    }
                }
                chosen_conn = conn.connector_id;
                chosen_enc = conn.encoder_id;
                chosen_mode = best;
                found_any = 1;
                if (is_dsi) found_dsi = 1;
            }
        }
        free(modes); free(c_encs); free(props); free(prop_vals);
        if (found_dsi) break;
    }

    if (!found_any) {
        fprintf(stderr, "DRM: no connected display with modes\n");
        free(fb_ids); free(crtc_ids); free(conn_ids); free(enc_ids);
        goto fail_close;
    }

    uint32_t chosen_crtc = 0;
    if (chosen_enc != 0) {
        struct drm_mode_get_encoder enc;
        memset(&enc, 0, sizeof(enc));
        enc.encoder_id = chosen_enc;
        if (ioctl(fd, DRM_IOCTL_MODE_GETENCODER, &enc) == 0) {
            if (enc.crtc_id != 0) {
                chosen_crtc = enc.crtc_id;
            } else {
                for (uint32_t i = 0; i < res.count_crtcs; i++) {
                    if (enc.possible_crtcs & (1U << i)) {
                        chosen_crtc = crtc_ids[i];
                        break;
                    }
                }
            }
        }
    }
    if (chosen_crtc == 0) chosen_crtc = crtc_ids[0];
    free(fb_ids); free(crtc_ids); free(conn_ids); free(enc_ids);

    struct drm_mode_create_dumb creq;
    memset(&creq, 0, sizeof(creq));
    creq.width = chosen_mode.hdisplay;
    creq.height = chosen_mode.vdisplay;
    creq.bpp = 32;
    if (ioctl(fd, DRM_IOCTL_MODE_CREATE_DUMB, &creq) < 0) {
        perror("DRM_IOCTL_MODE_CREATE_DUMB");
        goto fail_close;
    }

    struct drm_mode_map_dumb mreq;
    memset(&mreq, 0, sizeof(mreq));
    mreq.handle = creq.handle;
    if (ioctl(fd, DRM_IOCTL_MODE_MAP_DUMB, &mreq) < 0) {
        perror("DRM_IOCTL_MODE_MAP_DUMB");
        goto fail_close;
    }

    void *map = mmap(NULL, creq.size, PROT_READ | PROT_WRITE, MAP_SHARED, fd, mreq.offset);
    if (map == MAP_FAILED) {
        perror("mmap dumb fb");
        goto fail_close;
    }
    uint32_t *px = (uint32_t *)map;
    size_t n_px = (size_t)creq.size / 4;
    for (size_t i = 0; i < n_px; i++) {
        px[i] = 0xFF003040U;
    }
    munmap(map, creq.size);

    struct drm_mode_fb_cmd2 fbcmd;
    memset(&fbcmd, 0, sizeof(fbcmd));
    fbcmd.width = chosen_mode.hdisplay;
    fbcmd.height = chosen_mode.vdisplay;
    fbcmd.pixel_format = DRM_FORMAT_XRGB8888;
    fbcmd.handles[0] = creq.handle;
    fbcmd.pitches[0] = creq.pitch;
    fbcmd.offsets[0] = 0;
    fbcmd.flags = 0;
    if (ioctl(fd, DRM_IOCTL_MODE_ADDFB2, &fbcmd) < 0) {
        perror("DRM_IOCTL_MODE_ADDFB2");
        goto fail_close;
    }

    struct drm_mode_crtc crtc;
    memset(&crtc, 0, sizeof(crtc));
    crtc.set_connectors_ptr = (uintptr_t)&chosen_conn;
    crtc.count_connectors = 1;
    crtc.crtc_id = chosen_crtc;
    crtc.fb_id = fbcmd.fb_id;
    crtc.mode = chosen_mode;
    crtc.mode_valid = 1;
    if (ioctl(fd, DRM_IOCTL_MODE_SETCRTC, &crtc) < 0) {
        perror("DRM_IOCTL_MODE_SETCRTC");
        goto fail_close;
    }

    write_sysfs("/sys/class/backlight/panel0-backlight/brightness", "2000");

    printf("DRM linear active: crtc=%u conn=%u %ux%u@%u pitch=%u fb=%u\n",
           chosen_crtc, chosen_conn,
           chosen_mode.hdisplay, chosen_mode.vdisplay, chosen_mode.vrefresh,
           creq.pitch, fbcmd.fb_id);
    fflush(stdout);
    usleep(150000);
    return fd;

fail_close:
    close(fd);
restart_ui:
    (void)system("start vendor.qti.hardware.display.composer >/dev/null 2>&1 || true");
    (void)system("start hal_hndisplayengine_default >/dev/null 2>&1 || true");
    (void)system("start display-hal >/dev/null 2>&1 || true");
    (void)system("start surfaceflinger >/dev/null 2>&1 || true");
    return -1;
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
    int no_smmu_bypass = 0;
    char *img_path = NULL;
    char *dtb_path = NULL;

    for (int i = 1; i < argc; i++) {
        if (strcmp(argv[i], "--dry-run") == 0) {
            dry_run = 1;
        } else if (strcmp(argv[i], "--blank-display") == 0) {
            blank_display = 1;
        } else if (strcmp(argv[i], "--no-smmu-bypass") == 0) {
            no_smmu_bypass = 1;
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
            fprintf(stderr, "Usage: %s [--dry-run] [--blank-display] [--no-smmu-bypass] [--stage 1|2|3] <Image> <dtb>\n", argv[0]);
            return 1;
        }
    }

    if (!img_path || !dtb_path) {
        fprintf(stderr, "Usage: %s [--dry-run] [--blank-display] [--no-smmu-bypass] [--stage 1|2|3] <Image> <dtb>\n", argv[0]);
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

        // Stop camera/media/audio userspace services and touch SPI daemon (best-effort).
        (void)system("stop cameraserver >/dev/null 2>&1 || true");
        (void)system("stop vendor.camera-provider >/dev/null 2>&1 || true");
        (void)system("stop media >/dev/null 2>&1 || true");
        (void)system("stop audioserver >/dev/null 2>&1 || true");
        (void)system("stop aptouch_daemon >/dev/null 2>&1 || true");
        (void)system("killall -STOP aptouch_daemon >/dev/null 2>&1 || true");

        int drm_fd = -1;
        if (blank_display) {
            (void)system("input keyevent 223 >/dev/null 2>&1 || true");
            for (int i = 0; i < 20 && !backlight_is_off(); i++) {
                usleep(100000);
            }
            (void)system("stop surfaceflinger >/dev/null 2>&1 || true");
            usleep(200000);
        } else {
            drm_fd = setup_linear_drm();
            if (drm_fd < 0) {
                fprintf(stderr, "Linear DRM handoff setup failed; aborting cleanly.\n");
                return 1;
            }
            mode |= 0x10U;
            if (no_smmu_bypass) mode |= 0x20U;
        }
        (void)drm_fd;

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
             "cfg=%lx,%lx,%lx,%lx,%lx,%x",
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
