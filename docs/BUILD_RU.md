# Сборка и запуск HakiOS (`v0.62e`) на `ruby` с нуля

> [English version (BUILD.md)](BUILD.md)

Пошаговая инструкция от чистой Windows 10/11 до загрузочного образа **`boot_a`** с **iOS 16.5 (Darwin 22.5)**, **аппаратным GPU Arm Mali-G68 MC4 (Valhall `v9` @ 800 МГц, Mesa 25.0.7 Panfrost OpenGL ES 3.1)**, рабочим тачем **FT3680** и персистентным `/private/var`. Разделы Android и `userdata` на телефоне вообще не трогаются.

---

## 0. Что понадобится

- **Телефон:** Redmi Note 12 Pro 5G (`ruby`, MT6877) с разблокированным загрузчиком и USB-кабелем.
  - **Сначала сохрани свой стоковый `boot.img`** (из архива текущей прошивки или через TWRP/root) в `C:\platform-tools\boot.img` для мгновенного отката на Android. Прошивается **только `boot_a`**.
- **ПК:** Windows 10/11 (x86_64) с включённой виртуализацией в BIOS и **~25 ГБ свободного места** (пик при распаковке IPSW и сборке Mesa ~20 ГБ, после очистки остаётся ~11 ГБ).
- **IPSW:** Apple iOS 16.5 (`20F66`) для iPhone X (`iPhone10,3,iPhone10,6_16.5_20F66_Restore.ipsw`) — скачать с [ipsw.me](https://ipsw.me/iPhone10,3) (файлы Apple и `identity.h` в git не кладутся).
  - SHA-256: `c1091c401f67e3aa7cdfeb2cc19e6c79be3c957aae4e097a019e9ccea07d52f2`

---

## 1. Настройка Windows с нуля (WSL2, `fastboot`, `usbipd-win`)

Открой **PowerShell от имени администратора**:

```powershell
# 1. Установка WSL2 и Debian (перезагрузи ПК, если попросит, затем задай логин/пароль Linux)
wsl --install -d Debian

# 2. Установка usbipd-win (пробрасывает USB-сеть телефона в WSL2)
winget install --exact dorssel.usbipd-win
```

3. Скачай **Android SDK Platform-Tools** (`fastboot.exe`, `adb.exe`), распакуй в `C:\platform-tools\` и положи туда свой бэкап `boot.img`.

> **Важно:** все репозитории, распаковку IPSW и сборку держи **внутри файловой системы WSL (`~/hackios/`)**, а не на `/mnt/c/` — на NTFS сборка тормозит в разы и ломаются симлинки/права Linux.

---

## 2. Пакеты и iOS-тулчейн внутри WSL2 Debian

Открой терминал **Debian (WSL2)** и поставь зависимости для XNU, UEFI-загрузчика и Mesa:

```bash
sudo apt update
sudo apt install -y \
  build-essential git curl wget ca-certificates make cmake ninja-build meson \
  clang lld llvm llvm-dev gawk bison flex m4 perl pkg-config \
  autoconf automake libtool p7zip-full xz-utils unzip \
  python3 python-is-python3 python3-dev python3-pip python3-venv python3-mako python3-yaml python3-packaging \
  uuid-dev libssl-dev libxml2-dev zlib1g-dev liblzma-dev libtinfo6 iproute2 usbutils

# UEFI/Tiano-компрессор для build_v50.py (package_image.py)
pip3 install --user --break-system-packages eficompressor lzfse
```

Установи **тулчейн Theos для Linux** (`ld64`, `ldid`, `cctools`) и **`iPhoneOS16.5.sdk`** в `~/theos`:

```bash
mkdir -p ~/theos/toolchain ~/theos/sdks

# 1. Кросс-линкер и утилиты Mach-O для Linux (внутри архива уже лежит linux/iphone/)
curl -fL "https://github.com/L1ghtmann/llvm-project/releases/latest/download/iOSToolchain-$(uname -m).tar.xz" \
  | tar -xJ -C ~/theos/toolchain

# 2. SDK iOS 16.5 (sparse-checkout скачает только iPhoneOS16.5.sdk, без старых SDK)
rm -rf /tmp/theos-sdks
git clone --depth 1 --filter=blob:none --sparse https://github.com/theos/sdks.git /tmp/theos-sdks
git -C /tmp/theos-sdks sparse-checkout set iPhoneOS16.5.sdk
mv /tmp/theos-sdks/iPhoneOS16.5.sdk ~/theos/sdks/
rm -rf /tmp/theos-sdks

# Проверка, что оба на месте (должны вывести пути без ошибок)
ls -d ~/theos/toolchain/linux/iphone/bin/ld ~/theos/toolchain/linux/iphone/bin/ldid ~/theos/sdks/iPhoneOS16.5.sdk/usr/include
```

---

## 3. Клонирование репозиториев и применение патчей `ruby`

```bash
mkdir -p ~/hackios && cd ~/hackios

# 1. Базовое ядро HakiOS на проверенном коммите
git clone https://github.com/oosexgang/hakios-xnu-kernel.git
(cd hakios-xnu-kernel && git checkout 63fc2b4)

# 2. Этот репозиторий (UEFI-загрузчик, драйверы MT6877/Mali-G68, патчи Mesa, NBD)
git clone https://github.com/SergShast2010/hackios-ruby.git ruby

# 3. Применить наши драйверы, конфиги, патчи Mesa Valhall v9 и утилиты userland
~/hackios/ruby/tools/apply_ruby_overlay.sh

# 4. Скачать и пропатчить исходники Apple XNU 8796.121.2 + собрать хост-утилиты (mig, xnu-clang)
cd ~/hackios/hakios-xnu-kernel
./xnu/apply.sh
~/hackios/ruby/tools/apply_ruby_overlay.sh --xnu-src-only
./xnu-deps/setup.sh
```

### Базовый контейнер UEFI (`inputs/Mu-ruby-v0.32b-appsync.img`)

Скрипт `build_v50.py` упаковывает наш UEFI-загрузчик и ядро поверх базового контейнера Mu-Silicium (`inputs/Mu-ruby-v0.32b-appsync.img`, 6.6 МБ, без файлов Apple). Файл уже включён в репозиторий — дополнительно скачивать или копировать ничего не нужно.

---

## 4. Извлечение iOS 16.5 (`20F66`) из IPSW

Укажи путь к скачанному IPSW (например, `/mnt/c/Users/<имя>/Downloads/...`), сверь SHA-256 и извлеки только нужные для NBD файлы (без лишнего `system.apfs`):

```bash
# В WSL диски Windows всегда пишутся через /mnt/c/... с прямыми слешами /
IPSW="/mnt/c/Users/<имя>/Downloads/iPhone10,3,iPhone10,6_16.5_20F66_Restore.ipsw"
sha256sum "$IPSW"   # ~30-60 сек через /mnt/c
# Должно совпасть: c1091c401f67e3aa7cdfeb2cc19e6c79be3c957aae4e097a019e9ccea07d52f2

cd ~/hackios/hakios-xnu-kernel
mkdir -p sysimage

# 1. Apple DeviceTree -> генерация xnuloader/identity.h (D22AP / iPhone10,3)
python3 sysimage/ipsw-member.py "$IPSW" Firmware/all_flash/DeviceTree.d22ap.im4p sysimage/DeviceTree.d22ap.im4p
./xnuloader/mkidentity.sh sysimage/DeviceTree.d22ap.im4p > xnuloader/identity.h

# 2. Сырые APFS cryptex-образы OS и App (отдаются напрямую через ruby_nbd.py)
python3 sysimage/ipsw-member.py "$IPSW" 096-04666-078.dmg sysimage/cryptex-os.dmg
python3 sysimage/ipsw-member.py "$IPSW" 096-03536-083.dmg sysimage/cryptex-app.dmg
7z x -y -osysimage/cryptex-app sysimage/cryptex-app.dmg > sysimage/extract-cryptex-app.log 2>&1 || true

# 3. rootfs DMG -> rootfs.slt + var.skel + plist-ы LaunchDaemons/xpc (~3.8 МБ для build.sh) + raw rootfs.apfs (5.24 ГиБ)
python3 sysimage/ipsw-member.py "$IPSW" 096-04088-077.dmg sysimage/rootfs.dmg
7z l -slt sysimage/rootfs.dmg > sysimage/rootfs.slt
python3 sysimage/mkvarskel.py sysimage/rootfs.slt > sysimage/var.skel
mkdir -p sysimage/rootfs/usr/lib
7z x -y -osysimage/rootfs sysimage/rootfs.dmg \
  System/Library/LaunchDaemons System/Library/LaunchAngels System/Library/xpc > sysimage/extract-plists.log
python3 tools/apfs/dmg.py extract sysimage/rootfs.dmg sysimage/rootfs.apfs --apfs
rm -f sysimage/rootfs.dmg

# 4. Чистый sparse-файл 2 ГиБ для персистентного /private/var (отформатируется при первом старте iOS)
truncate -s 2G sysimage/var.hfs
```

После удаления временного `rootfs.dmg` папка `sysimage/` занимает **~8.5 ГБ**.

---

## 5. Компиляция ядра, Mesa Panfrost `v9`, userland и `boot_a`

### 5.1 Сборка ядра XNU (MT6877 + Mali-G68 MC4 @ 800 МГц)

```bash
cd ~/hackios/hakios-xnu-kernel
python3 tools/hakios-config.py defconfig ruby
make kernel -j$(nproc)
```

> Если линковщик пишет `ld: library not found for -lfirehose_kernel` (значит `./xnu-deps/setup.sh` ранее оборвался на stage 2), выполни `./xnu-deps/setup.sh --stage2` и повтори `make kernel -j$(nproc)`.

На выходе: `~/hackios/hakios-xnu-kernel/hakios-kernel` (~15 МБ Mach-O).

### 5.2 Сборка Mesa 25.0.7 Panfrost (Valhall `v9` / Mali-G68 `0x9204`)

```bash
cd ~/hackios/hakios-xnu-kernel
DRIVERS="softpipe,panfrost" ./tools/mk-mesa.sh
```

Скрипт сам скачает `mesa-25.0.7.tar.xz` (с проверкой SHA-256), применит `panfrost-darwin.patch` (Valhall `v9`, ID `0x9204`, zero-copy `IOSurface` без Transaction Elimination), соберёт библиотеку через `xnu-clang` и положит её в `prebuilt/mesa/libOSMesa.8.dylib` (~14 МБ).

### 5.3 Сборка userland (`flashboot.apfs` + `root.apfs`)

```bash
cd ~/hackios/hakios-xnu-kernel/userland
FLASHBOOT=1 CRYPTEXES=flash REST=1 QUIET=1 GL=1 RC_JOBS=rc.jobs.ruby ./build.sh
```

На выходе два образа:
- `userland/flashboot.apfs` (512 КБ) — крошечный `md0` внутри `boot_a` (`stage0`).
- `userland/root.apfs` (~5.8 МиБ) — раздаётся по USB NBD как `/dev/nbd1`: `init`, 413 системных демонов (`REST=1`), `libhakios.dylib`, `libhakios.sb.dylib`, `libhakios.gl.dylib`, `libOSMesa.8.dylib`, `ruby_ctld` (`:2323`), `mali_test`, `gl_test` и `rwtouch`.

*(При дальнейших правках только userland или Mesa перепрошивать `boot_a` не нужно — достаточно пересобрать `root.apfs` и перезапустить `ruby_nbd.py`.)*

### 5.4 Сборка `boot_a`-образов

```bash
cd ~/hackios/ruby

# Основной образ: начальные логи -> настоящее яблочко iOS 16.5 -> SpringBoard
python3 build_v50.py --darwin --apple-splash \
  --out out/v62e-splash \
  --image-name Mu-ruby-v0.62e-darwin-splash.img

# Отладочный (verbose-консоль на весь экран)
python3 build_v50.py --darwin \
  --out out/v62e \
  --image-name Mu-ruby-v0.62e-darwin.img

# Копирование образов и авто-проброса USB в Windows platform-tools
cp out/v62e-splash/Mu-ruby-v0.62e-darwin-splash.img /mnt/c/platform-tools/
cp out/v62e/Mu-ruby-v0.62e-darwin.img /mnt/c/platform-tools/
cp tools/ruby_usb_auto.ps1 /mnt/c/platform-tools/
```

*(Если `hakios-xnu-kernel` лежит в другом месте, задай `export HAKIOS_KERNEL_DIR=/твой/путь` перед запуском `build_v50.py` и `ruby_nbd.py`.)*

---

## 6. Прошивка и запуск на `ruby`

### Одноразовая привязка `usbipd` (только при самом первом запуске)

Когда телефон впервые загрузится в XNU и появится в Windows как `1209:0003 (HakiOS USB ECM)`, выполни один раз в **PowerShell от администратора**:

```powershell
usbipd list                     # Найди BUSID устройства 1209:0003 (например, 1-8)
usbipd bind --busid 1-8         # Сохраняется навсегда; дальше права админа не нужны
```

### Обычный запуск (без гонки со временем)

1. **Окно 1 — WSL2 Debian** (запусти *до* перезагрузки телефона; один раз спросит пароль `sudo` для `cdc_ether` и `192.168.7.1/24`):
   ```bash
   python3 ~/hackios/ruby/tools/ruby_nbd.py --darwin --auto-net
   ```
   Убедись, что активны все 3 юнита: `unit0` (`7978 MiB, RO`), `unit1` (`root.apfs, RO`), `unit2` (`var.hfs, 2048 MiB, RW`).

2. **Окно 2 — Windows PowerShell** (сам пробросит `1209:0003` в WSL2 за ~1 секунду после загрузки телефона):
   ```powershell
   powershell -ExecutionPolicy Bypass -File C:\platform-tools\ruby_usb_auto.ps1
   ```

3. **Окно 3 — Windows PowerShell** (переведи телефон в fastboot через `VolDown + Power`, прошей `boot_a`, кабель не вытыкай):
   ```powershell
   cd C:\platform-tools
   .\fastboot.exe flash boot_a .\Mu-ruby-v0.62e-darwin-splash.img
   .\fastboot.exe reboot
   ```

4. **Кнопки и диагностика:**
   - **Power:** разбудить / погасить экран.
   - **Удержание VolDown (~0.7 с):** кнопка `HOME` (разблокировка / выход на рабочий стол).
   - **Удержание VolUp + VolDown (~1.5 с):** чистый возврат в сводку UEFI.
   - **Проверка GPU, тача и NBD по USB из WSL2:**
     ```bash
     cd ~/hackios/ruby
     python3 tools/ruby_net.py cmd "sysctl kern.hakios.mali"
     python3 tools/ruby_net.py cmd "sysctl kern.hakios.mtk_touch"
     python3 tools/ruby_net.py cmd "run /redwood/bin/gl_test fill"
     python3 tools/ruby_net.py cmd nbd
     ```
   - **Сброс настроек iOS** (если сломал SpringBoard настройкой вроде «Жирный шрифт» или «Увеличение экрана»): останови `ruby_nbd.py` и запусти с `--reset-var`:
     ```bash
     python3 ~/hackios/ruby/tools/ruby_nbd.py --darwin --auto-net --reset-var
     ```
   - **Откат на Android в любой момент:**
     ```powershell
     cd C:\platform-tools
     .\fastboot.exe flash boot_a .\boot.img
     .\fastboot.exe reboot
     ```

---

## 7. Шпаргалка по пересборке после правок

| Что менялось | Что пересобрать | Прошивать `boot_a`? |
|---|---|---|
| Драйвер ядра (`hakios.mtk_*.c`, `hakios.mali.cpp`, `MiniIO*.cpp`) | `make kernel -j$(nproc)` → `build_v50.py --darwin --apple-splash` | **Да** |
| Загрузчик / `boot-args` (`ebsprobe/v50_loader.c`) | `build_v50.py --darwin --apple-splash` | **Да** |
| Mesa Panfrost (`tools/mesa/*`) | `DRIVERS="softpipe,panfrost" ./tools/mk-mesa.sh` → пересобрать `root.apfs` | **Нет** (перезапустить `ruby_nbd.py`) |
| Userland (`init`, `libhakios*.dylib`, `ruby_ctld`, `rc.jobs`) | `FLASHBOOT=1 CRYPTEXES=flash REST=1 QUIET=1 GL=1 RC_JOBS=rc.jobs.ruby ./build.sh` | **Нет** (перезапустить `ruby_nbd.py`) |
