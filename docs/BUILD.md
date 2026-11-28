# Building & Running HakiOS (`v0.62e`) on `ruby` From Scratch

> [Русская версия (BUILD_RU.md)](BUILD_RU.md)

This guide covers everything from a clean Windows 10/11 PC to a bootable **`boot_a`** image running **iOS 16.5 (Darwin 22.5)** with **hardware Arm Mali-G68 MC4 (Valhall `v9` @ 800 MHz, Mesa 25.0.7 Panfrost OpenGL ES 3.1)**, **FT3680 touchscreen**, **persistent `/private/var`**, and **zero modification to Android/userdata partitions**.

---

## 0. Requirements

- **Phone:** Redmi Note 12 Pro 5G (`ruby`, MT6877), unlocked bootloader, USB cable.
  - **Back up your stock `boot.img` first** (e.g. from your current ROM zip or TWRP/root) and keep it in `C:\platform-tools\boot.img`. Only `boot_a` is ever flashed; Android and all user data stay untouched.
- **PC:** Windows 10/11 (x86_64) with virtualization enabled in BIOS, **~25 GB free disk space** (peak ~20 GB during IPSW extraction and Mesa compilation; ~11 GB steady state).
- **IPSW:** Apple iOS 16.5 (`20F66`) for iPhone X (`iPhone10,3,iPhone10,6_16.5_20F66_Restore.ipsw`) — download from [ipsw.me](https://ipsw.me/iPhone10,3) (do not commit Apple files or `identity.h` to git).
  - Expected SHA-256: `c1091c401f67e3aa7cdfeb2cc19e6c79be3c957aae4e097a019e9ccea07d52f2`

---

## 1. Windows Setup (WSL2, `fastboot`, `usbipd-win`)

Run in **PowerShell as Administrator**:

```powershell
# 1. Install WSL2 with Debian (reboot Windows if prompted, then create your Linux user)
wsl --install -d Debian

# 2. Install usbipd-win (forwards the phone's USB CDC-ECM network interface into WSL2)
winget install --exact dorssel.usbipd-win
```

3. Download **Android SDK Platform-Tools** (`fastboot.exe` / `adb.exe`) and unpack to `C:\platform-tools\`. Copy your stock `boot.img` there as a rollback backup.

> **Important:** Keep all repositories, IPSW extractions, and builds inside WSL's Linux filesystem (`~/hackios/`), **never** under `/mnt/c/` — NTFS is slow for compilation and breaks Linux symlinks/permissions.

---

## 2. WSL2 Debian Dependencies & iOS Toolchain

Open the **Debian (WSL2)** terminal and install the build tools:

```bash
sudo apt update
sudo apt install -y \
  build-essential git curl wget ca-certificates make cmake ninja-build meson \
  clang lld llvm llvm-dev gawk bison flex m4 perl pkg-config \
  autoconf automake libtool p7zip-full xz-utils unzip \
  python3 python-is-python3 python3-dev python3-pip python3-venv python3-mako python3-yaml python3-packaging \
  uuid-dev libssl-dev libxml2-dev zlib1g-dev liblzma-dev libtinfo6 iproute2 usbutils

# UEFI/Tiano compressor required by build_v50.py (package_image.py)
pip3 install --user --break-system-packages eficompressor lzfse
```

Install the **Theos Linux iPhone toolchain** (`ld64`, `ldid`, `cctools`) and **`iPhoneOS16.5.sdk`** into `~/theos`:

```bash
mkdir -p ~/theos/toolchain ~/theos/sdks

# 1. Prebuilt Linux -> Darwin toolchain (archive already contains linux/iphone/)
curl -fL "https://github.com/L1ghtmann/llvm-project/releases/latest/download/iOSToolchain-$(uname -m).tar.xz" \
  | tar -xJ -C ~/theos/toolchain

# 2. iPhoneOS 16.5 SDK (sparse-checkout fetches only iPhoneOS16.5.sdk)
rm -rf /tmp/theos-sdks
git clone --depth 1 --filter=blob:none --sparse https://github.com/theos/sdks.git /tmp/theos-sdks
git -C /tmp/theos-sdks sparse-checkout set iPhoneOS16.5.sdk
mv /tmp/theos-sdks/iPhoneOS16.5.sdk ~/theos/sdks/
rm -rf /tmp/theos-sdks

# Verify both are in place
ls -d ~/theos/toolchain/linux/iphone/bin/ld ~/theos/toolchain/linux/iphone/bin/ldid ~/theos/sdks/iPhoneOS16.5.sdk/usr/include
```

---

## 3. Clone Repositories & Apply `ruby` Overlay

```bash
mkdir -p ~/hackios && cd ~/hackios

# 1. Upstream HakiOS XNU kernel pinned to the tested base commit
git clone https://github.com/oosexgang/hakios-xnu-kernel.git
(cd hakios-xnu-kernel && git checkout 63fc2b4)

# 2. This repository (MT6877 UEFI loader, drivers, Mesa Valhall v9 patches, NBD host tools)
git clone https://github.com/SergShast2010/hackios-ruby.git ruby

# 3. Apply ruby drivers, device config, Mesa Panfrost v9 patches, and userland tools
~/hackios/ruby/tools/apply_ruby_overlay.sh

# 4. Fetch & patch Apple XNU 8796.121.2 source tree + build host tools (mig, xnu-clang, ld64)
cd ~/hackios/hakios-xnu-kernel
./xnu/apply.sh
~/hackios/ruby/tools/apply_ruby_overlay.sh --xnu-src-only
./xnu-deps/setup.sh
```

### UEFI Packaging Base (`inputs/Mu-ruby-v0.32b-appsync.img`)

`build_v50.py` repacks the UEFI/Android `boot.img` shell using `inputs/Mu-ruby-v0.32b-appsync.img` (6.6 MB Mu-Silicium UEFI container, no Apple files). It is already tracked in this repository, so no manual download or copy is needed.

---

## 4. Extract iOS 16.5 (`20F66`) Assets From IPSW

Place `iPhone10,3,iPhone10,6_16.5_20F66_Restore.ipsw` somewhere accessible (e.g. `~/Downloads/` or `/mnt/c/Users/<you>/Downloads/`), verify its SHA-256, and extract only what NBD needs (no wasted `system.apfs` copy):

```bash
# In WSL, Windows drives live under /mnt/c/... with forward slashes
IPSW="/mnt/c/Users/<you>/Downloads/iPhone10,3,iPhone10,6_16.5_20F66_Restore.ipsw"
sha256sum "$IPSW"   # ~30-60s over /mnt/c
# Expect: c1091c401f67e3aa7cdfeb2cc19e6c79be3c957aae4e097a019e9ccea07d52f2

cd ~/hackios/hakios-xnu-kernel
mkdir -p sysimage

# 1. Extract Apple DeviceTree and generate xnuloader/identity.h (D22AP / iPhone10,3)
python3 sysimage/ipsw-member.py "$IPSW" Firmware/all_flash/DeviceTree.d22ap.im4p sysimage/DeviceTree.d22ap.im4p
./xnuloader/mkidentity.sh sysimage/DeviceTree.d22ap.im4p > xnuloader/identity.h

# 2. Extract raw APFS OS & App cryptexes (served directly by ruby_nbd.py)
python3 sysimage/ipsw-member.py "$IPSW" 096-04666-078.dmg sysimage/cryptex-os.dmg
python3 sysimage/ipsw-member.py "$IPSW" 096-03536-083.dmg sysimage/cryptex-app.dmg
7z x -y -osysimage/cryptex-app sysimage/cryptex-app.dmg > sysimage/extract-cryptex-app.log 2>&1 || true

# 3. Extract rootfs DMG -> rootfs.slt + var.skel + LaunchDaemons/xpc plists (~3.8 MB for build.sh) + raw rootfs.apfs (5.24 GiB)
python3 sysimage/ipsw-member.py "$IPSW" 096-04088-077.dmg sysimage/rootfs.dmg
7z l -slt sysimage/rootfs.dmg > sysimage/rootfs.slt
python3 sysimage/mkvarskel.py sysimage/rootfs.slt > sysimage/var.skel
mkdir -p sysimage/rootfs/usr/lib
7z x -y -osysimage/rootfs sysimage/rootfs.dmg \
  System/Library/LaunchDaemons System/Library/LaunchAngels System/Library/xpc > sysimage/extract-plists.log
python3 tools/apfs/dmg.py extract sysimage/rootfs.dmg sysimage/rootfs.apfs --apfs
rm -f sysimage/rootfs.dmg

# 4. Create a blank 2 GiB sparse persistent /private/var image (formatted on first boot by iOS)
truncate -s 2G sysimage/var.hfs
```

Disk usage in `sysimage/` after cleanup is **~8.5 GB** (`rootfs.apfs` 5.24 GiB + `cryptex-os.dmg` 2.54 GiB + `cryptex-app.dmg` 10 MiB + sparse `var.hfs`).

---

## 5. Compile Kernel, Mesa Panfrost `v9`, Userland & `boot_a`

### 5.1 Build XNU Kernel (with MT6877 drivers + Mali-G68 MC4 @ 800 MHz)

```bash
cd ~/hackios/hakios-xnu-kernel
python3 tools/hakios-config.py defconfig ruby
make kernel -j$(nproc)
```

> If linking fails with `ld: library not found for -lfirehose_kernel` (which means `./xnu-deps/setup.sh` previously stopped before stage 2), run `./xnu-deps/setup.sh --stage2` and retry `make kernel -j$(nproc)`.

Output: `~/hackios/hakios-xnu-kernel/hakios-kernel` (~15 MB Mach-O).

### 5.2 Build Mesa 25.0.7 Panfrost (Valhall `v9` / Mali-G68 `0x9204`)

```bash
cd ~/hackios/hakios-xnu-kernel
DRIVERS="softpipe,panfrost" ./tools/mk-mesa.sh
```

This downloads `mesa-25.0.7.tar.xz` (SHA-256 verified), applies `panfrost-darwin.patch` (Valhall `v9`, Mali-G68 `0x9204`, Darwin zero-copy `IOSurface` without Transaction Elimination), compiles with `xnu-clang` + `iPhoneOS16.5.sdk`, and installs `prebuilt/mesa/libOSMesa.8.dylib` (~14 MB, fake-signed).

### 5.3 Build Userland (`flashboot.apfs` + `root.apfs`)

```bash
cd ~/hackios/hakios-xnu-kernel/userland
FLASHBOOT=1 CRYPTEXES=flash REST=1 QUIET=1 GL=1 RC_JOBS=rc.jobs.ruby ./build.sh
```

What this builds:
- `userland/flashboot.apfs` (512 KiB) — tiny `md0` ramdisk packed into `boot_a` (`stage0` + mountpoints).
- `userland/root.apfs` (~5.8 MiB compressed) — served over USB NBD as `/dev/nbd1`: `init`, 413 LaunchDaemons (`REST=1`), `libhakios.dylib`, `libhakios.sb.dylib`, `libhakios.gl.dylib`, `libOSMesa.8.dylib`, `ruby_ctld` (`:2323`), `mali_test`, `gl_test`, and `rwtouch`.

*(If you only changed `userland` or Mesa later, you do **not** need to reflash `boot_a` — just rebuild `root.apfs` and restart `ruby_nbd.py`.)*

### 5.4 Build Bootable `boot_a` Images

```bash
cd ~/hackios/ruby

# Recommended: early kernel logs -> real iOS 16.5 Apple TGA splash -> SpringBoard
python3 build_v50.py --darwin --apple-splash \
  --out out/v62e-splash \
  --image-name Mu-ruby-v0.62e-darwin-splash.img

# Optional: verbose console throughout boot (for debugging)
python3 build_v50.py --darwin \
  --out out/v62e \
  --image-name Mu-ruby-v0.62e-darwin.img

# Copy images + USB auto-attach helper to Windows platform-tools
cp out/v62e-splash/Mu-ruby-v0.62e-darwin-splash.img /mnt/c/platform-tools/
cp out/v62e/Mu-ruby-v0.62e-darwin.img /mnt/c/platform-tools/
cp tools/ruby_usb_auto.ps1 /mnt/c/platform-tools/
```

*(If your `hakios-xnu-kernel` is not at `~/hackios/hakios-xnu-kernel`, export `HAKIOS_KERNEL_DIR=/your/path` before running `build_v50.py` and `ruby_nbd.py`.)*

---

## 6. Flash & Boot on `ruby`

### One-Time `usbipd` Bind (First Boot Only)

The very first time `ruby` boots into XNU and presents `1209:0003 (HakiOS USB ECM)` to Windows, bind it once in **PowerShell as Administrator**:

```powershell
usbipd list                     # Find BUSID of 1209:0003 (e.g. 1-8)
usbipd bind --busid 1-8         # Persisted across reboots; admin is not needed again
```

### Every Boot (No Race Conditions)

1. **Window 1 — WSL2 Debian** (start *before* rebooting the phone; asks `sudo` once to load `cdc_ether` and assign `192.168.7.1/24`):
   ```bash
   python3 ~/hackios/ruby/tools/ruby_nbd.py --darwin --auto-net
   ```
   Verify 3 units appear: `unit0` (`7978 MiB, RO`), `unit1` (`root.apfs, RO`), and `unit2` (`var.hfs, 2048 MiB, RW`).

2. **Window 2 — Windows PowerShell** (auto-attaches `1209:0003` into WSL2 within ~1 second of boot):
   ```powershell
   powershell -ExecutionPolicy Bypass -File C:\platform-tools\ruby_usb_auto.ps1
   ```

3. **Window 3 — Windows PowerShell** (put phone into fastboot via `VolDown + Power`, flash `boot_a`, keep USB cable plugged in):
   ```powershell
   cd C:\platform-tools
   .\fastboot.exe flash boot_a .\Mu-ruby-v0.62e-darwin-splash.img
   .\fastboot.exe reboot
   ```

4. **Controls & Diagnostics on Device:**
   - **Power:** wake / sleep display.
   - **Hold VolDown (~0.7 s):** `HOME` button (unlocks Lock Screen / returns to Home Screen).
   - **Hold VolUp + VolDown (~1.5 s):** clean return to UEFI summary screen (`mtk_buttons`).
   - **Live telemetry & GPU verification from WSL2:**
     ```bash
     cd ~/hackios/ruby
     python3 tools/ruby_net.py cmd "sysctl kern.hakios.mali"
     python3 tools/ruby_net.py cmd "sysctl kern.hakios.mtk_touch"
     python3 tools/ruby_net.py cmd "run /redwood/bin/gl_test fill"
     python3 tools/ruby_net.py cmd nbd
     ```
   - **Factory-reset iOS settings** (if a Settings tweak breaks SpringBoard): stop `ruby_nbd.py` and restart with `--reset-var`:
     ```bash
     python3 ~/hackios/ruby/tools/ruby_nbd.py --darwin --auto-net --reset-var
     ```
   - **Rollback to Android anytime:**
     ```powershell
     cd C:\platform-tools
     .\fastboot.exe flash boot_a .\boot.img
     .\fastboot.exe reboot
     ```

---

## 7. Quick Rebuild Cheatsheet

| What you changed | Commands to rebuild | Reflash `boot_a`? |
|---|---|---|
| Kernel driver (`hakios.mtk_*.c`, `hakios.mali.cpp`, `MiniIO*.cpp`) | `make kernel -j$(nproc)` → `build_v50.py --darwin --apple-splash` | **Yes** |
| Bootloader / `boot-args` (`ebsprobe/v50_loader.c`) | `build_v50.py --darwin --apple-splash` | **Yes** |
| Mesa Panfrost (`tools/mesa/*`) | `DRIVERS="softpipe,panfrost" ./tools/mk-mesa.sh` → rebuild `root.apfs` | **No** (restart `ruby_nbd.py`) |
| Userland (`init`, `libhakios*.dylib`, `ruby_ctld`, `rc.jobs`) | `FLASHBOOT=1 CRYPTEXES=flash REST=1 QUIET=1 GL=1 RC_JOBS=rc.jobs.ruby ./build.sh` | **No** (restart `ruby_nbd.py`) |

> **Tip:** Avoid toggling **Bold Text** or **Display Zoom** in iOS Settings — both trigger a font-cache respring that crashes SpringBoard under HakiOS. If triggered, recover in 10 seconds with `--reset-var`.
