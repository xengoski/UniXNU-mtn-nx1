#!/system/bin/sh
# Run as root on Honor X9d (MTN-NX1) right BEFORE your EL1 warm-handover LKM jumps to boot-ios27-ice.img.
# Ensures pending F2FS metadata is flushed and keeps UFS controller powered/awake so the live
# dm-default-key ICE hardware keyslot stays programmed across the warm handover.
set -eu
sync
echo 0 > /sys/devices/platform/soc/1d84000.ufshc/clkgate_enable 2>/dev/null || true
echo 0 > /sys/devices/platform/soc/1d84000.ufshc/auto_hibern8 2>/dev/null || true
echo on > /sys/devices/platform/soc/1d84000.ufshc/power/control 2>/dev/null || true
echo "UFS ready for warm handover (clkgate=$(cat /sys/devices/platform/soc/1d84000.ufshc/clkgate_enable 2>/dev/null || echo ?), auto_h8=$(cat /sys/devices/platform/soc/1d84000.ufshc/auto_hibern8 2>/dev/null || echo ?), pwr=$(cat /sys/devices/platform/soc/1d84000.ufshc/power/control 2>/dev/null || echo ?))"
