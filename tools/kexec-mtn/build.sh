#!/usr/bin/env bash
set -euo pipefail
DIR="$(cd "$(dirname "$0")" && pwd)"
cd "$DIR"

clang --target=aarch64-linux-gnu -O2 -c kexec_mtn_asm.S -o kexec_mtn_asm.o
clang --target=aarch64-linux-gnu -O2 -Wall -Wextra -ffreestanding -fno-stack-protector -fno-builtin \
  -mno-outline-atomics -mbranch-protection=pac-ret -ffixed-x18 -fno-pic -mcmodel=large -fno-sanitize=cfi \
  -c kexec_mtn_mod.c -o kexec_mtn_mod.o
clang --target=aarch64-linux-gnu -O2 -Wall -Wextra -ffreestanding -fno-stack-protector -fno-builtin \
  -mno-outline-atomics -mbranch-protection=pac-ret -ffixed-x18 -fno-pic -mcmodel=large -fno-sanitize=cfi \
  -c kexec_mtn_core.c -o kexec_mtn_core.o

ld.lld -r -o kexec_mtn.ko kexec_mtn_asm.o kexec_mtn_mod.o kexec_mtn_core.o

ALLOWED="^(module_layout|_printk|__kmalloc|kfree|vzalloc|vfree|__arch_copy_from_user|param_ops_charp)$"
BAD="$(llvm-nm -u kexec_mtn.ko | awk '{print $NF}' | grep -Ev "$ALLOWED" || true)"
if [ -n "$BAD" ]; then
  echo "ERROR: unexpected undefined symbols in kexec_mtn.ko:" >&2
  echo "$BAD" >&2
  exit 1
fi

aarch64-linux-gnu-gcc -O2 -Wall -Wextra -static mtn-kexec.c -o mtn-kexec

ls -lh kexec_mtn.ko mtn-kexec
readelf -S kexec_mtn.ko | grep -E "modinfo|this_module|__versions|__param|note"
