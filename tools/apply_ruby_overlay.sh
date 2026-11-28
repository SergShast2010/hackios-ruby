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
    (cd "$K" && git apply --check "$CFG/hakios-xnu-kernel-v0.62e.patch" 2>/dev/null \
        && git apply "$CFG/hakios-xnu-kernel-v0.62e.patch" \
        || echo "[ruby-overlay] Patch already applied or tree modified; continuing with file copies")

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

    if ! grep -q "kern.hakios_boot_splash" "$XNU_SRC/iokit/Kernel/MiniIOMobileFramebuffer.cpp"; then
        (cd "$XNU_SRC" && patch -p1 --batch --forward < "$CFG/xnu-v0.61-fb-splash.patch")
    fi
    if ! grep -q "virtual_space_start += alloc_size;" "$XNU_SRC/osfmk/arm/io_map.c"         || ! grep -q "FEAT_CCIDX" "$XNU_SRC/osfmk/arm64/caches_asm.s"; then
        (cd "$XNU_SRC" && patch -p1 --batch --forward < "$CFG/xnu-v0.54d-fixes.patch" || true)
    fi
    grep -q "kern.hakios_boot_splash" "$XNU_SRC/iokit/Kernel/MiniIOMobileFramebuffer.cpp"         || { echo "ERROR: MiniIOMobileFramebuffer.cpp splash patch missing!" >&2; exit 1; }
    grep -q "virtual_space_start += alloc_size;" "$XNU_SRC/osfmk/arm/io_map.c"         || { echo "ERROR: io_map.c 16K overlap fix missing!" >&2; exit 1; }
    grep -q "FEAT_CCIDX" "$XNU_SRC/osfmk/arm64/caches_asm.s"         || { echo "ERROR: caches_asm.s FEAT_CCIDX fix missing!" >&2; exit 1; }
else
    echo "[ruby-overlay] Note: $XNU_SRC does not exist yet."
    echo "  Run '(cd $K && xnu/apply.sh)' first, then re-run:"
    echo "  $RUBY_DIR/tools/apply_ruby_overlay.sh --xnu-src-only $K"
fi

echo "[ruby-overlay] Done."
