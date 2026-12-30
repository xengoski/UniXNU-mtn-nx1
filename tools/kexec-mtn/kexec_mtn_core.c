typedef unsigned char u8;
typedef unsigned int u32;
typedef unsigned long long u64;
typedef unsigned long size_t;

extern char *kexec_mtn_cfg;
extern int _printk(const char *fmt, ...);
extern void *__kmalloc(unsigned long size, unsigned int flags);
extern void kfree(const void *objp);
extern void *vzalloc(unsigned long size);
extern void vfree(const void *addr);
extern unsigned long __arch_copy_from_user(void *to, const void *from, unsigned long n);

extern u64 kexec_va_to_pa(u64 va);
extern void kexec_read_sysregs(u64 out[6]);
extern void kexec_dcache_clean_poc(u64 start, u64 len);
extern void kexec_icache_inval_all(void);
extern void kexec_call_void(void *fn);
extern void kexec_trampoline_start(u64 sg_head_phys, u64 entry_phys, u64 dtb_phys, u64 tramp_phys, u64 l1_phys, u64 mode);
extern char kexec_trampoline_end[];

#define IMG_DST     0xA8000000ULL
#define DTB_DST     0xB1000000ULL
#define AVOID_START 0xA7000000ULL
#define AVOID_END   0xD4000000ULL
#define DISP_START  0xE3940000ULL
#define DISP_END    0xE6440000ULL
#define GFP_KERNEL  0xcc0U
#define MAX_IMG     0x0F000000ULL
#define MAX_DTB     0x00F00000ULL
#define MAX_REJECT  131072U

static void my_memcpy(void *dst, const void *src, size_t n) {
    u8 *d = (u8 *)dst;
    const u8 *s = (const u8 *)src;
    while (n--) *d++ = *s++;
}

static void my_memset(void *dst, int c, size_t n) {
    u8 *d = (u8 *)dst;
    while (n--) *d++ = (u8)c;
}

static int parse_hex_u64(const char **s, u64 *out) {
    const char *p = *s;
    u64 val = 0;
    int digits = 0;
    while (*p) {
        char ch = *p;
        int v;
        if (ch >= '0' && ch <= '9') v = ch - '0';
        else if (ch >= 'a' && ch <= 'f') v = ch - 'a' + 10;
        else if (ch >= 'A' && ch <= 'F') v = ch - 'A' + 10;
        else break;
        val = (val << 4) | (u64)v;
        digits++;
        p++;
    }
    if (digits == 0) return -1;
    *out = val;
    *s = p;
    return 0;
}

struct sg_ent { u64 src; u64 dst; u64 len; };

static void *alloc_safe_page(void **rej_pages, unsigned int *rej_cnt) {
    while (1) {
        void *va = __kmalloc(4096, GFP_KERNEL);
        if (!va) return 0;
        u64 par = kexec_va_to_pa((u64)va);
        if (par & 1ULL) { kfree(va); return 0; }
        u64 pa = par & 0x0000fffffffff000ULL;
        if (((u64)va & 0xfffULL) != 0 ||
            (pa >= AVOID_START && pa < AVOID_END) ||
            (pa >= DISP_START && pa < DISP_END)) {
            if (*rej_cnt >= MAX_REJECT) { kfree(va); return 0; }
            rej_pages[(*rej_cnt)++] = va;
            continue;
        }
        return va;
    }
}

int kexec_mtn_init(void) {
    if (!kexec_mtn_cfg) return -22;

    const char *p = kexec_mtn_cfg;
    u64 img_va, img_len, dtb_va, dtb_len, smp_stop_va, dry_run;
    if (parse_hex_u64(&p, &img_va) || *p++ != ',') return -22;
    if (parse_hex_u64(&p, &img_len) || *p++ != ',') return -22;
    if (parse_hex_u64(&p, &dtb_va) || *p++ != ',') return -22;
    if (parse_hex_u64(&p, &dtb_len) || *p++ != ',') return -22;
    if (parse_hex_u64(&p, &smp_stop_va) || *p++ != ',') return -22;
    if (parse_hex_u64(&p, &dry_run)) return -22;
    while (*p == ' ' || *p == '\t' || *p == '\n' || *p == '\r') p++;
    if (*p) return -22;

    if (img_len <= 64 || img_len > MAX_IMG || dtb_len <= 40 || dtb_len > MAX_DTB) return -22;

    u64 sr[6];
    kexec_read_sysregs(sr);
    if ((((sr[0] >> 2) & 3ULL)) != 1ULL) return -22;

    int attr_idx = -1;
    for (int i = 0; i < 8; i++) {
        if (((sr[3] >> (i * 8)) & 0xffULL) == 0xffULL) { attr_idx = i; break; }
    }
    if (attr_idx < 0) return -22;

    unsigned long data_pages_count = ((img_len + 4095UL) >> 12) + ((dtb_len + 4095UL) >> 12);
    unsigned long sg_pages_count = (data_pages_count + 169UL) / 170UL + 2UL;

    void **data_pages = (void **)vzalloc(data_pages_count * sizeof(void *));
    void **sg_pages   = (void **)vzalloc(sg_pages_count * sizeof(void *));
    void **rej_pages  = (void **)vzalloc(MAX_REJECT * sizeof(void *));
    if (!data_pages || !sg_pages || !rej_pages) {
        if (data_pages) vfree(data_pages);
        if (sg_pages) vfree(sg_pages);
        if (rej_pages) vfree(rej_pages);
        return -12;
    }

    unsigned int data_cnt = 0, sg_cnt = 0, rej_cnt = 0;
    void *tramp_va = 0, *l1_va = 0, *l2_va = 0, *l3_va = 0;

    tramp_va = alloc_safe_page(rej_pages, &rej_cnt);
    if (!tramp_va) goto fail;
    u64 tramp_phys = kexec_va_to_pa((u64)tramp_va) & 0x0000fffffffff000ULL;

    l1_va = alloc_safe_page(rej_pages, &rej_cnt);
    if (!l1_va) goto fail;
    u64 l1_phys = kexec_va_to_pa((u64)l1_va) & 0x0000fffffffff000ULL;

    l2_va = alloc_safe_page(rej_pages, &rej_cnt);
    if (!l2_va) goto fail;
    u64 l2_phys = kexec_va_to_pa((u64)l2_va) & 0x0000fffffffff000ULL;

    l3_va = alloc_safe_page(rej_pages, &rej_cnt);
    if (!l3_va) goto fail;
    u64 l3_phys = kexec_va_to_pa((u64)l3_va) & 0x0000fffffffff000ULL;

    if (tramp_phys >= (1ULL << 39)) goto fail;
    u64 tramp_sz = (u64)kexec_trampoline_end - (u64)kexec_trampoline_start;
    if (tramp_sz > 4096) goto fail;

    my_memset(l1_va, 0, 4096);
    my_memset(l2_va, 0, 4096);
    my_memset(l3_va, 0, 4096);

    ((u64 *)l1_va)[(tramp_phys >> 30) & 0x1ff] = l2_phys | 3ULL;
    ((u64 *)l2_va)[(tramp_phys >> 21) & 0x1ff] = l3_phys | 3ULL;
    ((u64 *)l3_va)[(tramp_phys >> 12) & 0x1ff] =
        tramp_phys | (1ULL << 54) | (1ULL << 10) | (3ULL << 8) | ((u64)attr_idx << 2) | 3ULL;

    my_memcpy(tramp_va, (const void *)kexec_trampoline_start, (size_t)tramp_sz);

    u64 img_off = 0;
    void *sg_head_va = 0;
    u64 sg_head_phys = 0;
    void *sg_cur_va = 0;
    unsigned int sg_idx = 0;

    while (img_off < img_len) {
        void *page_va = alloc_safe_page(rej_pages, &rej_cnt);
        if (!page_va) { goto fail; }
        data_pages[data_cnt++] = page_va;
        u64 page_phys = kexec_va_to_pa((u64)page_va) & 0x0000fffffffff000ULL;

        u64 chunk = img_len - img_off;
        if (chunk > 4096) chunk = 4096;
        if (__arch_copy_from_user(page_va, (const void *)(img_va + img_off), chunk) != 0) { goto fail; }
        if (img_off == 0) {
            u8 *hdr = (u8 *)page_va;
            if (!(hdr[56] == 'A' && hdr[57] == 'R' && hdr[58] == 'M' && hdr[59] == 'd')) { goto fail; }
        }

        if (!sg_head_va) {
            sg_head_va = alloc_safe_page(rej_pages, &rej_cnt);
            if (!sg_head_va) { goto fail; }
            sg_pages[sg_cnt++] = sg_head_va;
            my_memset(sg_head_va, 0, 4096);
            sg_head_phys = kexec_va_to_pa((u64)sg_head_va) & 0x0000fffffffff000ULL;
            sg_cur_va = sg_head_va;
            sg_idx = 0;
        }

        struct sg_ent *ents = (struct sg_ent *)sg_cur_va;
        ents[sg_idx].src = page_phys;
        ents[sg_idx].dst = IMG_DST + img_off;
        ents[sg_idx].len = chunk;
        sg_idx++;

        if (sg_idx == 170) {
            void *next_sg_va = alloc_safe_page(rej_pages, &rej_cnt);
            if (!next_sg_va) { goto fail; }
            sg_pages[sg_cnt++] = next_sg_va;
            my_memset(next_sg_va, 0, 4096);
            u64 next_sg_phys = kexec_va_to_pa((u64)next_sg_va) & 0x0000fffffffff000ULL;
            *(u64 *)((u8 *)sg_cur_va + 4080) = next_sg_phys;
            sg_cur_va = next_sg_va;
            sg_idx = 0;
        }

        img_off += chunk;
    }

    u64 dtb_off = 0;
    while (dtb_off < dtb_len) {
        void *page_va = alloc_safe_page(rej_pages, &rej_cnt);
        if (!page_va) { goto fail; }
        data_pages[data_cnt++] = page_va;
        u64 page_phys = kexec_va_to_pa((u64)page_va) & 0x0000fffffffff000ULL;

        u64 chunk = dtb_len - dtb_off;
        if (chunk > 4096) chunk = 4096;
        if (__arch_copy_from_user(page_va, (const void *)(dtb_va + dtb_off), chunk) != 0) { goto fail; }
        if (dtb_off == 0) {
            u8 *hdr = (u8 *)page_va;
            if (!(hdr[0] == 0xd0 && hdr[1] == 0x0d && hdr[2] == 0xfe && hdr[3] == 0xed)) { goto fail; }
        }

        if (!sg_head_va) {
            sg_head_va = alloc_safe_page(rej_pages, &rej_cnt);
            if (!sg_head_va) { goto fail; }
            sg_pages[sg_cnt++] = sg_head_va;
            my_memset(sg_head_va, 0, 4096);
            sg_head_phys = kexec_va_to_pa((u64)sg_head_va) & 0x0000fffffffff000ULL;
            sg_cur_va = sg_head_va;
            sg_idx = 0;
        }

        struct sg_ent *ents = (struct sg_ent *)sg_cur_va;
        ents[sg_idx].src = page_phys;
        ents[sg_idx].dst = DTB_DST + dtb_off;
        ents[sg_idx].len = chunk;
        sg_idx++;

        if (sg_idx == 170) {
            void *next_sg_va = alloc_safe_page(rej_pages, &rej_cnt);
            if (!next_sg_va) { goto fail; }
            sg_pages[sg_cnt++] = next_sg_va;
            my_memset(next_sg_va, 0, 4096);
            u64 next_sg_phys = kexec_va_to_pa((u64)next_sg_va) & 0x0000fffffffff000ULL;
            *(u64 *)((u8 *)sg_cur_va + 4080) = next_sg_phys;
            sg_cur_va = next_sg_va;
            sg_idx = 0;
        }

        dtb_off += chunk;
    }

    _printk("kexec_mtn: EL=%llu SCTLR=%llx TCR=%llx MAIR=%llx attr=%d mode=%llx dtb=%llx tramp=%llx l1=%llx data=%u sg=%u rej=%u\n",
            (sr[0] >> 2) & 3, sr[1], sr[2], sr[3], attr_idx, dry_run, DTB_DST, tramp_phys, l1_phys, data_cnt, sg_cnt, rej_cnt);

    if ((dry_run & 0xfULL) == 1ULL) {
        for (unsigned int i = 0; i < data_cnt; i++) kfree(data_pages[i]);
        for (unsigned int i = 0; i < sg_cnt; i++) kfree(sg_pages[i]);
        for (unsigned int i = 0; i < rej_cnt; i++) kfree(rej_pages[i]);
        kfree(l1_va); kfree(l2_va); kfree(l3_va); kfree(tramp_va);
        vfree(data_pages); vfree(sg_pages); vfree(rej_pages);
        return -125;
    }

    for (unsigned int i = 0; i < data_cnt; i++) kexec_dcache_clean_poc((u64)data_pages[i], 4096);
    for (unsigned int i = 0; i < sg_cnt; i++) kexec_dcache_clean_poc((u64)sg_pages[i], 4096);
    kexec_dcache_clean_poc((u64)l1_va, 4096);
    kexec_dcache_clean_poc((u64)l2_va, 4096);
    kexec_dcache_clean_poc((u64)l3_va, 4096);
    kexec_dcache_clean_poc((u64)tramp_va, 4096);
    kexec_icache_inval_all();

    if (smp_stop_va != 0) kexec_call_void((void *)smp_stop_va);

    kexec_trampoline_start(sg_head_phys, IMG_DST, DTB_DST, tramp_phys, l1_phys, dry_run);
    return 0;

fail:
    for (unsigned int i = 0; i < data_cnt; i++) kfree(data_pages[i]);
    for (unsigned int i = 0; i < sg_cnt; i++) kfree(sg_pages[i]);
    for (unsigned int i = 0; i < rej_cnt; i++) kfree(rej_pages[i]);
    if (tramp_va) kfree(tramp_va);
    if (l1_va) kfree(l1_va);
    if (l2_va) kfree(l2_va);
    if (l3_va) kfree(l3_va);
    vfree(data_pages); vfree(sg_pages); vfree(rej_pages);
    return -12;
}
