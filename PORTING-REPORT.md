# Honor X9d (`MTN-NX1`) — SM6650 (`volcano6`) UniXNU Porting Report

Updated: 2026-12-29 — **Complete live hardware extraction verified via read-only KernelSU root dump.**

> **Scope note:** All data below was pulled strictly read-only from the connected phone (`AUYFVB6313008726`). No flash partitions, GPT entries, or bootloaders were modified.

---

## 1. Verified Live Hardware Profile (Honor X9d `MTN-NX1`)

| Field | Verified Value | Source |
| --- | --- | --- |
| Model / Codename | `MTN-NX1` / `HNMTN-Q1` (HW rev `HN2MTNM`, SKU `MTN-N21`) | `getprop` |
| SoC / `msm-id` | `VOLCANO6` / **`SM6650`** · **`soc_id=640`, rev `1.0`** (`qcom,msm-id = <640 0x10000>`) | `/sys/devices/soc0/*` |
| CPU | `4× Cortex-A520 (0xd80)` + `4× Cortex-A720 (0xd81)` (ARMv9.2, PSCI 1.0 `smc`) | `/proc/cpuinfo` |
| RAM | 12 GB LPDDR4X (`ddr_device_type = 7`, `present: 12,004,148 kB`, `managed: 11,720,288 kB`) | `live.dtb` + `dmesg` |
| High DRAM (safe XNU bank) | `0x8C0000000`–`0xAEF180000` (**`0x22F180000` = 8.74 GiB**) — stops strictly before Honor reserved `0xAEF180000`–`0xAFFFFEFFF` | `live.dtb` + `iomem_real.txt` |
| GPU | `Adreno810v1` (`qcom,adreno-gpu-gen8-3-0`, `ubwc-mode = 4`, **`highest_bank_bit = 14`**) | `sysfs` + `live.dtb` |
| GPU Firmware (pulled) | `gen80300_gmu.bin` (88,980 B), `gen80300_sqe.fw` (85,844 B), Honor-signed `gen80300_zap.mbn` (15,448 B ELF32) | `../firmware/live-dump/fw/` |
| UEFI Bootloader | **`BOOT.MXF.2.1-01955-LANAI-1.98554.17`** (`MilosLAA` — same `01955-LANAI-1` branch as `asteroids`!) | `uefi_a.img` |
| XBL Memory Map | Extracted intact from `xbl_config_a.img` FDT @ `0x03a298` (`59,903` B, `qcom,uefimem`) | `xbl_dtbs/xbl_0003a298.dts` |
| Display Panel | `1200×2640` AMOLED, `60`/`90`/`120 Hz`, `71×157 mm` (`429 dpi`), `DISPLAY_P3`, `lcdkit` (`panel_SN /0-/>>HKS-113/O.521.A33`) | `dumpsys` + `live.dtb` |
| `Display_Reserved` / `splash_region` | **`0xE3940000` + `0x02B00000`** (`cont_splash_region`) — **identical to `asteroids`!** | `live.dtb` + `xbl_0003a298.dts` |
| `gpu_microcode_region` | **`0x9EA9A000` + `0x2000`** (`no-map`) — **identical to `asteroids`!** | `live.dtb` |
| `aop_cmd_db_region` | **`0x81C60000` + `0x20000`** (`no-map`) — **identical to `asteroids`!** | `live.dtb` |
| Touch Controller | **`honor,thp` (`spi0.0` @ `0xa80000`, 10 MHz SPI, IRQ GPIO `0x13`, RST `0x14`, CS `0x03`)** — sub-profiles for `focaltech`, `synaptics_thp`, `goodix_thp` | `live.dtb` + `bus_devices.txt` |
| Audio SmartPAs | Awinic **`aw882xx_smartpa`** (`i2c-3 @ 0x30, 0x35`) + FourSemi **`fs19xx`** (`0x57`) + **`fs182x`** (`0x62`) · bins in `/odm/firmware/` | `bus_devices.txt` + `live.dtb` |
| Wi-Fi / BT | **`17110040.qcom,wcn6750`** (same WCN6750 chip as `asteroids`) | `sysfs` + `extra_fw_list.txt` |
| Power / Vol-Down Keys | `c42d000.qcom,spmi:qcom,pmk8550@0:pon_hlos@1300` (`pm8941-pwrkey`) | `dmesg.txt` |
| Storage (`userdata`) | `sda62`: `220.91 GiB`, 4 KiB LBAs **`first_lba = 0x3c2800`**, **`last_lba = 0x3afcdff`** | `sda_parts.txt` |
| OS / Security | MagicOS `11.0.0.131(C901E5R103P1)` (Android 17, patch `2026-10-01`), GKI `6.1.157`, `flash.locked=1`, AVB `1.4` | `getprop` + `cmdline.txt` |

---

## 2. Critical Diffs vs. Nothing Phone (3a) (`asteroids`, SM7635)

| Area | `asteroids` (SM7635) | `MTN-NX1` (SM6650 / `volcano6`) | Impact |
| --- | --- | --- | --- |
| `qcom,msm-id` | `636` | **`640`** | Same `volcano.dtsi` core registers |
| UEFI Branch | `BOOT.MXF.2.1-01955-LANAI-1.88923.2` | `BOOT.MXF.2.1-01955-LANAI-1.98554.17` | **Same branch** — check `SPMIDxe`/`ClockDxe` patches against Honor `uefi_a.img` |
| High DRAM Ceiling | `0xAFFE00000` (12 GB) | **`0xAEF180000`** | **Honor reserves `0xAEF180000–0xAFFFFEFFF`** (`mtnnx1-MemoryMapLib.c` caps cleanly at `0xAEF180000`) |
| Honor Low-DDR Reservations | None | **`Rainbow_Reserved @ 0xA5000000 (0x20000)`**, **`BootFail_Reserved @ 0xA5400000 (0x400000)`** | Added verbatim to `mtnnx1-MemoryMapLib.c` |
| `TZApps_Reserved` | `0xE9500000 + 0x05500000` | **`0xE9500000 + 0x01200000`** | Updated in `mtnnx1-MemoryMapLib.c` |
| `DXE_Heap1` / `GMU_Pool` | `0xE6440000 + 0x024C0000` | `0xE6440000 + 0x024C0000` | **Identical** (`GMU_Pool` 32 MiB @ `0xE6440000`, `DXE_Heap1` `0x004C0000` @ `0xE8440000`) |
| GPU Power-Level Bins | `pwrlevels-1` first (`[2,0]` → **1050 MHz**), `pwrlevels-0` second | `pwrlevels-0` first (`[65778,65777]` → **1150 MHz**), `pwrlevels-1` second (`[2,0]` → **895 MHz**) | **Real diff captured** in `scripts/data/a810-gmu-votes.json` |
| GMU OPPs & `command_db` | `350 MHz @ 64`, `650 MHz @ 128`; `0x81c60000` | Identical | **Direct match** |
| Display Panel | `1080×2392` @ 120 Hz (387 dpi) | **`1200×2640` @ 120 Hz (429 dpi, `71×157 mm`)** | Updated in `board.toml` |
| Touch IC | `FT3683G` | **Honor `THP0` SPI (`spi0.0 @ 0xa80000`, `focaltech`/`synaptics_thp`/`goodix_thp`)** | Needs custom `MtnTouchProbe` (after early `-v` / framebuffer boot) |
| Audio Amplifiers | `TFA9873` | **`aw882xx` (`0x30`, `0x35`) + `fs19xx` (`0x57`) + `fs182x` (`0x62`)** | Needs custom amp init (after display/touch) |

---

## 3. Generated Verified Port Files (`UniXNU-mtn-nx1/`)

- [`board.toml`](board.toml) — Complete Format-2 board config (`tomllib` verified, zero `TODO` placeholders in hardware addresses/LBAs)
- [`dts/mtn-nx1.dts`](dts/mtn-nx1.dts) — Board DTS inheriting `sm7635.dtsi` (`dtc` verified)
- [`mtnnx1-MemoryMapLib.c`](mtnnx1-MemoryMapLib.c) — Honor X9d Mu-Silicium `MemoryMapLib.c` from `xbl_config_a.img` + `iomem_real.txt`
- [`scripts/data/a810-gmu-votes.json`](scripts/data/a810-gmu-votes.json) — Extracted directly from live `MTN-NX1` `live.dtb` (`sha256` pinned)
- [`.github/workflows/build-ios27.yml`](.github/workflows/build-ios27.yml) — Draft Apple Silicon macOS GitHub Actions workflow (not pushed yet)

---

## 4. Build 1A — Completed & Verified (`SILICIUM_UEFI.fd` + `boot-mtn-nx1-uefi.img`)

Built locally on CachyOS (2026-12-29) with EDK2 `Mu_Basecore` + `CLANGPDB` (`DEBUG`), **zero errors**:

| Artifact | Size | SHA-256 |
| --- | --- | --- |
| `uefi-mtn-nx1/Build/mtnnx1Pkg/DEBUG_CLANGPDB/FV/SILICIUM_UEFI.fd` | `3,145,728 B` (`0x300000`) | `15852121bec3387753fa138cf056e51158af9035d4bf156b0a07c265554184e8` |
| `out/build1-uefi/boot-mtn-nx1-uefi.img` (BootShim + FD gzip + `live.dtb`, v4) | `1.7 MB` | `7f49fa914c1da44133ccfccad630e156975815a29516da33b1a12874793e4dad` |

Verified modules compiled into `mtnnx1Pkg`:
- `UniXNU.efi` (`168,448 B`), `UniXNUDxe.efi` (`74,752 B`), `DarwinBoot.efi` (`110,080 B`)
- `SimpleFbDxe.efi` (`75,264 B`, `1200×2640×32` @ `0xE3940000`)
- `ShengKeyInputDxe.efi` (`73,216 B`), `ShengBootMemoryDxe.efi` (`82,944 B`)
- `BootShim` (`192 B`, `_Payload = 0xc0`, ARM64 header exact)

Verified `01955-LANAI` DXE patches transplanted from `rootstockos/Device-Binaries` (`asteroids`):
- **`ClockDxe.patched.efi`** (`188,416 B`): unique 52-byte context match at Honor offset **`0xa82c`** (vs. `0xa814` on `asteroids`): `bl 0xa684` (`97ffff96`) → `mov w0, wzr` (`2a1f03e0`).
- **`SPMIDxe.patched.efi`** (`45,056 B`): unique 56-byte context match at Honor offset **`0x154c`** (exact same as `asteroids`): `cbz x0, 0x15f4; stp x29, x30, [sp, #-0x60]!` → `mov w0, wzr; ret`.
- All **37/37** active DXEs + **43/43** raw files + `SecParti.cfg` unpacked from Honor `uefi_a.img` (`FVMAIN_COMPACT` / `D14C51ED` GZIP-compressed FVs) into `uefi-mtn-nx1/Binaries/mtn-nx1/`.

---

## 5. Remaining Engineering Work (Build 1B — iOS 27 Kernel + `NativeMetal`)

1. **GitHub Actions `macos-26` build (Build 1B):** Push `xengoski/uefi-mtn-nx1` and `xengoski/UniXNU-mtn-nx1` (local git commits ready; proprietary Honor DXEs + `gen80300_*` + `live.dtb` included, IPSWs/`owner.pem`/`Build/`/`out/` excluded) and run `.github/workflows/build-ios27.yml` for `ios-27.0.1-24A446` + Adreno 810 `NativeMetal` + Data seed.
2. **Board signing & platform seed:** Generate a local owner signing key (never commit) and `unique_chip_id` seed.
3. **Storage (zero-GPT-touch):** Boot first with `RamBlock` on 12 GB RAM; then add pinned unencrypted extent-mapped backing file inside `sda62` (F2FS `FS_IOC_SET_PIN_FILE` + `FIEMAP` → `NativeUfs`).
4. **Peripherals (post-first-boot):** Write Honor `THP0` touch probe (verify active IC vendor among `focaltech`/`synaptics_thp`/`goodix_thp` on `spi0.0`) and `aw882xx`/`fs19xx` speaker amp init.
