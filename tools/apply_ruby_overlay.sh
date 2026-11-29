#!/usr/bin/env bash
# Apply Redmi Note 12 Pro 5G (ruby / MT6877 / Mali-G68 MC4) drivers, patches,
# Mesa Panfrost Valhall v9 patches and userland tools onto a clean checkout of
# oosexgang/hakios-xnu-kernel (base commit 63fc2b4).
#
# Usage:
#   ./tools/apply_ruby_overlay.sh [HAKIOS_KERNEL_DIR]
#   ./tools/apply_ruby_overlay.sh --xnu-src-only [HAKIOS_KERNEL_DIR]
set -euo pipefail

XNU_SRC_ONLY=0
if [ "${1:-}" = "--xnu-src-only" ]; then
    XNU_SRC_ONLY=1
    shift
fi

RUBY_DIR="$(cd "$(dirname "$0")/.." && pwd)"
CFG="$RUBY_DIR/v50-kernel-config"
K="${1:-${HAKIOS_KERNEL_DIR:-$HOME/hackios/hakios-xnu-kernel}}"

if [ ! -d "$K/.git" ]; then
    echo "ERROR: hakios-xnu-kernel repo not found at: $K" >&2
    exit 1
fi

if [ "$XNU_SRC_ONLY" -eq 0 ]; then
    echo "[ruby-overlay] Applying cumulative patch to $K ..."
    if (cd "$K" && git apply --check "$CFG/hakios-xnu-kernel-v0.62e.patch" 2>/dev/null); then
        (cd "$K" && git apply "$CFG/hakios-xnu-kernel-v0.62e.patch")
        echo "[ruby-overlay] Cumulative patch applied cleanly."
    elif (cd "$K" && git apply --reverse --check "$CFG/hakios-xnu-kernel-v0.62e.patch" 2>/dev/null); then
        echo "[ruby-overlay] Cumulative patch already applied."
    else
        echo "ERROR: hakios-xnu-kernel-v0.62e.patch failed to apply cleanly to $K!" >&2
        (cd "$K" && git apply --check "$CFG/hakios-xnu-kernel-v0.62e.patch") || true
        exit 1
    fi

    echo "[ruby-overlay] Installing ruby device config ..."
    mkdir -p "$K/devices/ruby/configs"
    cp "$CFG/device.conf" "$K/devices/ruby/device.conf"
    cp "$CFG/ruby_defconfig" "$K/devices/ruby/configs/ruby_defconfig"

    echo "[ruby-overlay] Installing MT6877 + Mali-G68 kernel drivers ..."
    cp "$CFG/drivers/hakios.mtk_mfg_mt6877.c" "$K/drivers/gpu/"
    cp "$CFG/drivers/hakios.mali.cpp"        "$K/drivers/gpu/"
    cp "$CFG/drivers/hakios.mtk_buttons.c"   "$K/drivers/input/"
    cp "$CFG/drivers/hakios.mtk_touch.c"     "$K/drivers/input/"
    cp "$CFG/drivers/hakios.mtk_usb_ecm.c"   "$K/drivers/net/"
cp "$CFG/drivers/hakios.mtk_cpufreq_mt6877.c" "$K/drivers/power/"
cp "$CFG/drivers/hakios.usb_wifi.c"           "$K/drivers/wifi/"
    cp "$CFG/drivers/hakios.mtk_ufs_ro.c"    "$K/drivers/storage/"
    cp "$CFG/drivers/hakios.nbd.c"           "$K/drivers/storage/"

    echo "[ruby-overlay] Installing Mesa 25.0.7 Panfrost Valhall v9 patches & hakios-drm ..."
    mkdir -p "$K/tools/mesa/hakios-drm"
    cp "$CFG/mesa/panfrost-darwin.patch"       "$K/tools/mesa/"
    cp "$CFG/mesa/turnip-darwin.patch"         "$K/tools/mesa/"
    cp "$CFG/mesa/hakios-drm/hakios_drm.c"     "$K/tools/mesa/hakios-drm/"
    cp "$CFG/mesa/hakios-drm/xf86drm.h"        "$K/tools/mesa/hakios-drm/"

    echo "[ruby-overlay] Installing ruby userland tools ..."
    cp "$CFG/userland/ruby_ctld.c"   "$K/userland/src/"
    cp "$CFG/userland/rc.jobs.ruby"  "$K/userland/"
    cp "$CFG/mali_test.c"            "$K/userland/src/"
fi

XNU_SRC="$K/xnu-src/xnu-8796.121.2"
if [ -d "$XNU_SRC" ]; then
    echo "[ruby-overlay] Patching extracted XNU source tree ($XNU_SRC) ..."
    cp "$CFG/drivers/hakios.nbd.h"      "$XNU_SRC/bsd/sys/hakios.nbd.h"
    cp "$CFG/drivers/MiniIOSurface.h"   "$XNU_SRC/iokit/Kernel/MiniIOSurface.h"
    cp "$CFG/drivers/MiniIOSurface.cpp" "$XNU_SRC/iokit/Kernel/MiniIOSurface.cpp"

    # Apply consolidated XNU source patch (idempotent: --forward skips already-applied hunks)
    (cd "$XNU_SRC" && patch -p1 --batch --forward -r - < "$CFG/xnu-src-v0.62e.patch" || true)

    # Verify all 9 required XNU source edits are present
    grep -q "hakios_nbd_init();" "$XNU_SRC/bsd/kern/bsd_init.c" \
        || { echo "ERROR: bsd_init.c hakios_nbd_init() patch missing!" >&2; exit 1; }
    grep -q "hakios_nbd_dev(" "$XNU_SRC/bsd/miscfs/apfs/apfs_vfsops.c" \
        || { echo "ERROR: apfs_vfsops.c hakios_nbd_dev() patch missing!" >&2; exit 1; }
    grep -q "kern.hakios_boot_splash" "$XNU_SRC/iokit/Kernel/MiniIOMobileFramebuffer.cpp" \
        || { echo "ERROR: MiniIOMobileFramebuffer.cpp splash patch missing!" >&2; exit 1; }
    grep -q "virtual_space_start += alloc_size;" "$XNU_SRC/osfmk/arm/io_map.c" \
        || { echo "ERROR: io_map.c 16K overlap fix missing!" >&2; exit 1; }
    grep -q "FEAT_CCIDX" "$XNU_SRC/osfmk/arm64/caches_asm.s" \
        || { echo "ERROR: caches_asm.s FEAT_CCIDX fix missing!" >&2; exit 1; }
    grep -q "hakios_nbd_quiesce();" "$XNU_SRC/osfmk/arm64/loader_return.c" \
        || { echo "ERROR: loader_return.c hakios_nbd_quiesce() patch missing!" >&2; exit 1; }
    grep -q "esr=0x%08x" "$XNU_SRC/osfmk/arm64/sleh.c" \
        || { echo "ERROR: sleh.c diagnostic patch missing!" >&2; exit 1; }
    grep -q "0xFF000000" "$XNU_SRC/osfmk/console/video_console.c" \
        || { echo "ERROR: video_console.c opaque alpha patch missing!" >&2; exit 1; }
    grep -q "console_putc_log" "$XNU_SRC/pexpert/arm/pe_kprintf.c" \
        || { echo "ERROR: pe_kprintf.c console_putc_log patch missing!" >&2; exit 1; }
else
    echo "[ruby-overlay] Note: $XNU_SRC does not exist yet."
    echo "  Run '(cd $K && xnu/apply.sh)' first, then re-run:"
    echo "  $RUBY_DIR/tools/apply_ruby_overlay.sh --xnu-src-only $K"
fi

echo "[ruby-overlay] Done."
