# HakiOS / XNU для Redmi Note 12 Pro 5G (`ruby`)

[![Device](https://img.shields.io/badge/device-Redmi%20Note%2012%20Pro%205G%20(ruby)-blue)](docs/HARDWARE.md)
[![SoC](https://img.shields.io/badge/SoC-MediaTek%20MT6877%20(Dimensity%201080)-purple)](docs/HARDWARE.md)
[![GPU](https://img.shields.io/badge/GPU-Mali--G68%20MC4%20(Valhall%20v9%20%40%20800%20MHz)-brightgreen)](#аппаратный-gpu-mali-g68-mc4-opengl-es-31)
[![Status](https://img.shields.io/badge/status-iOS%2016.5%20SpringBoard%20%2B%20Touch%20%2B%20GPU-brightgreen)](#подтверждение-на-железе-ios-165-на-ruby)
[![Latest](https://img.shields.io/badge/latest-v0.62e-informational)](https://github.com/SergShast2010/hackios-ruby/tags)

> [English version (README.md)](README.md) · **[Инструкция сборки с нуля (RU)](docs/BUILD_RU.md)** · **[From-Scratch Build Guide (EN)](docs/BUILD.md)**

Нативный запуск **Apple XNU 8796.121.2 (Darwin 22.5 / iOS 16.5 `20F66`)** на **Xiaomi Redmi Note 12 Pro 5G (`ruby`, MediaTek MT6877 / Dimensity 1080)** через собственный UEFI-загрузчик (`v50_loader.efi`) с **рабочим тачскрином FT3680**, **аппаратным GPU Arm Mali-G68 MC4 (Valhall `v9`) на Mesa 25.0.7 Panfrost OpenGL ES 3.1** и **без единого изменения разделов Android/UFS**.

Прошивается **только `boot_a`** (~6.56 МиБ) — корень iOS 16.5, OS/App cryptex-ы, userland и персистентный `/private/var` подаются с ПК по USB-кабелю через **HNBD v1**. Откат обратно в Android — одной командой `fastboot flash boot_a boot.img`.

---

## Подтверждение на железе: iOS 16.5 на `ruby`

| Рабочий стол iOS 16.5 (`SpringBoard`) | Экран блокировки iOS 16.5 | Автоподхват USB ECM + NBD (~1 с) |
| :---: | :---: | :---: |
| ![Рабочий стол iOS 16.5 на Redmi Note 12 Pro 5G](docs/media/v0.60b-ios165-homescreen.png) | ![Экран блокировки iOS 16.5 на Redmi Note 12 Pro 5G](docs/media/v0.60b-ios165-lockscreen.png) | ![Автоматическое подключение USB ECM и NBD](docs/media/v0.60b-nbd-auto-host.png) |

### Аппаратный GPU Mali-G68 MC4 (OpenGL ES 3.1)

Подтверждено на реальном `ruby` на этапах 1–4 (`v0.62a`–`v0.62d`), а в **`v0.62e`** подключён аппаратный `CoreAnimation` (`backboardd`/`SpringBoard`) и поднят разгон до 800 МГц:

- **Питание и чип:** MT6359P PMIF (`VSRAM_GPU = 0.75 В`, `VGPU = 0.75 В`), домены SPM `MFG0..MFG5` (`0x3f/0x3f`), `MFGPLL1` (`POSDIV_POWER_4`, 450 МГц проверено → 800 МГц по умолчанию в `v0.62e`), `GPU_ID = 0x92041010` (`Mali-G68 Valhall v9 r1p1`), все 4 шейдерных ядра `READY` (`0x50005`).
- **Ядро и IOKit:** 4-уровневый 48-битный AArch64 MMU, прерывания GICv3 `485/486/487` (`GPU/MMU/JOB`), IOKit-сервис `HakiosMali`, zero-copy импорт `IOSurface` с явной синхронизацией не-когерентного D-кэша (`22/22` проверок в `mali_test`).
- **Mesa 25.0.7 Panfrost (`Valhall v9`):** `gl_test` выполнил **943 / 943** аппаратных OpenGL ES 3.1 задач с `0` ошибок MMU и `0` утечек (`1125×2436` при 450 МГц: clear `0.26 мс`, 1 текстура с альфой `1.28 мс`, 4 текстуры `4.31 мс`).

---

## Схема загрузки (`v0.62e`)

```text
LK (стоковый загрузчик)
 └─► boot_a: Mu-Silicium UEFI + v50_loader.efi (Apple D22AP DeviceTree, 3x 1125×2436)
      └─► XNU 8796.121.2 (8/8 ядер, Mali-G68 MC4 @ 800 МГц, тач FT3680, USB ECM, HNBD)
           ├─► md0 (flashboot.apfs, 512 КБ) -> stage0 спокойно ждёт подъёма USB-линка
           ├─► /dev/nbd1 (RO) -> root.apfs (~5.8 МиБ: init, 413 демонов, Mesa Panfrost v9, ruby_ctld)
           ├─► /dev/nbd0 (RO composite, 7.79 ГиБ без склейки на диске):
           │     c=0: rootfs.apfs  |  c=1: Cryptexes/OS (dyld cache)  |  c=2: Cryptexes/App
           ├─► /dev/nbd2 (RW) -> var.hfs (2 ГиБ sparse персистентный HFS+ Journaled /private/var)
           └─► Настоящее яблочко iOS 16.5 (TGA) -> /sbin/launchd -> backboardd (Mali-G68) + SpringBoard
```

---

## Статус подсистем (`v0.62e`)

| Подсистема | Статус | Детали |
| :--- | :---: | :--- |
| UEFI → XNU (`v50_loader`) | **РАБОТАЕТ** | Live FDT, Apple `D22AP` DeviceTree, настоящее яблочко iOS 16.5, чистый возврат в UEFI |
| 8-ядерный SMP (`6×A55 + 2×A78`) | **РАБОТАЕТ** | PSCI CPU_ON, расширенный `FEAT_CCIDX` |
| Дисплей (`MiniIOMobileFramebuffer`) | **РАБОТАЕТ** | `1125×2436 @ 3x` на OLED `1080×2400`, 4 потока вывода, `fb_ca_hz=120`, непрозрачное гашение `0xFF000000` (без сплэша Xiaomi) |
| **GPU (`Mali-G68 MC4`, Valhall `v9`)** | **РАБОТАЕТ** | `hakios.mtk_mfg_mt6877.c` + `HakiosMali` IOKit + **Mesa 25.0.7 Panfrost v9** + `libhakios.gl.dylib` (`800 МГц`, zero-copy `IOSurface`) |
| **Тачскрин (`FocalTech FT3680`)** | **РАБОТАЕТ** | MT6360 LDO3/LDO2 + SPI3 + автозагрузка прошивки в PRAM (`0x5662`), координаты 0..65535 |
| Кнопки (`mtk_buttons`) | **РАБОТАЕТ** | `Power` экран · Удержание `VolDown` (0.7 с) = `HOME` · `VolUp+VolDown` (1.5 с) = возврат в UEFI |
| USB-сеть (`mtk_usb_ecm`) | **РАБОТАЕТ** | USB2 QMU DMA CDC-ECM (`1209:0003`, `192.168.7.2/24`) + консоль `ruby_ctld` (`:2323`) |
| Сетевое хранилище (`HNBD v1`) | **РАБОТАЕТ** | Составной `nbd0` (`7.79 ГиБ` RO), `nbd1` (`root.apfs` RO), `nbd2` (`var.hfs` RW) |
| UFS (`mtk_ufs_ro`) | **ТОЛЬКО ЧТЕНИЕ** | Строго `mtk_ufs_ro=1`; Android и `userdata` не затрагиваются |
| Userland iOS 16.5 (`SpringBoard`) | **РАБОТАЕТ** | `REST=1` (413 демонов), встроенные приложения, полные анимации (`ui_lite=0`), сохранение настроек |

---

## Быстрый старт

Подробная пошаговая инструкция **с нуля** (установка WSL2 Debian, `usbipd-win`, тулчейн Theos + SDK, распаковка IPSW, компиляция ядра, Mesa Panfrost v9, userland и `boot_a`) — в **[docs/BUILD_RU.md](docs/BUILD_RU.md)** (или на английском в **[docs/BUILD.md](docs/BUILD.md)**).

Когда образ уже собран, запуск занимает 3 команды без спешки:

```bash
# Окно 1 (WSL2 Debian) — запустить до перезагрузки телефона
python3 ~/hackios/ruby/tools/ruby_nbd.py --darwin --auto-net
```

```powershell
# Окно 2 (Windows PowerShell) — автопроброс 1209:0003 в WSL2 (~1 с)
powershell -ExecutionPolicy Bypass -File C:\platform-tools\ruby_usb_auto.ps1

# Окно 3 (Windows PowerShell, телефон в fastboot)
cd C:\platform-tools
.\fastboot.exe flash boot_a .\Mu-ruby-v0.62e-darwin-splash.img
.\fastboot.exe reboot
```

Проверка GPU и тача из WSL2 после загрузки SpringBoard:
```bash
cd ~/hackios/ruby
python3 tools/ruby_net.py cmd "sysctl kern.hakios.mali"
python3 tools/ruby_net.py cmd "sysctl kern.hakios.mtk_touch"
python3 tools/ruby_net.py cmd "run /redwood/bin/gl_test fill"
```

---

## Ключевые релизы

| Тег | Что сделано |
| :--- | :--- |
| `v0.60b` | Первый запуск **iOS 16.5 SpringBoard** на реальном `ruby` по USB NBD + автоподключение `ruby_usb_auto.ps1` |
| `v0.60c` | Персистентный `/private/var` (`var.hfs` HFS+ RW на `/dev/nbd2`) + `ruby_ctld` (`:2323`) + фикс MT6360 LDO2 |
| `v0.60e`–`f` | **Рабочий тач `FT3680`** (Boot ROM `0xEF` → загрузка PRAM), родной 3x `1125×2436`, `ui_lite=0`, 4 потока 60fps |
| `v0.61` | Убран сплэш Xiaomi при выключении экрана (`0xFF000000`), начальные логи → настоящее яблочко iOS 16.5, `REST=1` (413 демонов), `--reset-var` |
| `v0.62a`–`b` | **Mali-G68 MC4**: питание/клоки (`MFG0..5`, `MFGPLL1`), 4-уровневый 48-битный MMU, IRQ GICv3 `485..487`, 3/3 self-test (`stage=6`) |
| `v0.62c` | **IOKit-сервис `HakiosMali`** + zero-copy `IOSurface` + синхронизация D-кэша (`mali_test` 22/22 PASS) |
| `v0.62d` | **Mesa 25.0.7 Panfrost Valhall `v9`** (`0x9204`) + `gl_test` **943/943** аппаратных OpenGL ES 3.1 задач (`0` ошибок MMU) |
| **`v0.62e`** | **Аппаратный OpenGL ES 3.1 CoreAnimation (`backboardd`/`SpringBoard`)** + разгон `MFGPLL1` до **800 МГц** |

---

## Документация

- [docs/BUILD_RU.md](docs/BUILD_RU.md) — **Полная инструкция сборки и запуска с нуля (RU)**
- [docs/BUILD.md](docs/BUILD.md) — **Full from-scratch build & run guide (EN)**
- [docs/HARDWARE.md](docs/HARDWARE.md) — Проверенная карта железа и регистров MT6877 (`ruby`)
- [docs/history/IMPLEMENTATION_STATUS.md](docs/history/IMPLEMENTATION_STATUS.md) — История разработки с `v0.32b`

## Благодарности

- База XNU/Darwin и Panfrost/DRM: [`oosexgang/hakios-xnu-kernel`](https://github.com/oosexgang/hakios-xnu-kernel) и [`oosexgang/xnu-kernel-mtk-helio`](https://github.com/oosexgang/xnu-kernel-mtk-helio)
- Документация железа `ruby`: [`lky005/ruby-ios-bringup`](https://github.com/lky005/ruby-ios-bringup)
- UEFI-платформа: Project Mu / Mu-Silicium
