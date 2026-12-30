// SPDX-License-Identifier: GPL-2.0
// Exact GKI 6.1.157-android14-11 module ABI sections for Honor X9d (MTN-NX1).

typedef unsigned char u8;
typedef signed char s8;
typedef unsigned short u16;
typedef unsigned int u32;
typedef unsigned long long u64;

extern int init_module(void);
extern void cleanup_module(void);
extern char param_ops_charp[];
extern char module_layout[];

char *kexec_mtn_cfg = 0;
volatile void *const kexec_mtn_layout_ref = (void *)module_layout;

struct mtn_module {
	u8 pad0[0x18];
	char name[56];
	u8 pad1[0x170 - 0x50];
	int (*init)(void);
	u8 pad2[0x3d8 - 0x178];
	void (*exit)(void);
	u8 pad3[0x440 - 0x3e0];
};

__attribute__((section(".gnu.linkonce.this_module"), aligned(64), used))
struct mtn_module __this_module = {
	.name = "kexec_mtn",
	.init = init_module,
	.exit = cleanup_module,
};

struct mtn_kparam {
	const char *name;
	void *mod;
	const void *ops;
	u16 perm;
	s8 level;
	u8 flags;
	u32 pad;
	void *arg;
};

static const char kexec_mtn_cfg_name[] = "cfg";

__attribute__((section("__param"), aligned(8), used))
const struct mtn_kparam kexec_mtn_param_cfg = {
	.name = kexec_mtn_cfg_name,
	.mod = &__this_module,
	.ops = param_ops_charp,
	.perm = 0444,
	.level = -1,
	.flags = 0,
	.pad = 0,
	.arg = &kexec_mtn_cfg,
};

struct mtn_modversion {
	u64 crc;
	char name[56];
};

__attribute__((section("__versions"), aligned(8), used))
const struct mtn_modversion kexec_mtn_versions[] = {
	{ 0x00000000ea759d7fULL, "module_layout" },
	{ 0x0000000092997ed8ULL, "_printk" },
	{ 0x00000000eb233a45ULL, "__kmalloc" },
	{ 0x00000000037a0cbaULL, "kfree" },
	{ 0x0000000040a9b349ULL, "vzalloc" },
	{ 0x00000000999e8297ULL, "vfree" },
	{ 0x000000002be0c009ULL, "__arch_copy_from_user" },
	{ 0x00000000bb183429ULL, "param_ops_charp" },
};

__attribute__((section(".modinfo"), aligned(1), used))
const char kexec_mtn_modinfo[] =
	"license=GPL v2\0"
	"name=kexec_mtn\0"
	"vermagic=6.1.157-android14-11-gc7dd3fa941b3-ab15371444 SMP preempt mod_unload modversions aarch64\0"
	"depends=\0";

__attribute__((section(".note.Linux"), aligned(4), used))
const u8 kexec_mtn_note_linux[48] = {
	0x06, 0x00, 0x00, 0x00, 0x01, 0x00, 0x00, 0x00,
	0x00, 0x01, 0x00, 0x00, 'L',  'i',  'n',  'u',
	'x',  0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00,
	0x06, 0x00, 0x00, 0x00, 0x04, 0x00, 0x00, 0x00,
	0x01, 0x01, 0x00, 0x00, 'L',  'i',  'n',  'u',
	'x',  0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00,
};
