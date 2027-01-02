# Linux 6.1 on the Rockchip RK2928

Kernel patches, boot tools and hardware notes for running Linux 6.1 on Rockchip RK2928 devices. The work was done on one tablet, the **GoClever R104**, which came with Android and a 3.0.36+ kernel. Mainline Linux knows the RK2928 only in part: there is no device tree and no clock driver for it.

> **Warning.** This is experimental. Everything was tested on a single tablet. Some steps here write to the NAND that holds the loader, and we have no tested way to repair a broken loader. You use this at your own risk. The [RAM method](docs/ram-boot.md) with stage 6 writes nothing and is the place to start.

## What works

| Part | State on the real tablet |
|---|---|
| Serial console, timers, interrupts, clocks | works |
| SD card | works, reading and writing |
| Debian 8 from the SD card | works, as a normal system or with changes kept in RAM |
| Debian 13 from the SD card | works, also as the default system, see [debian13.md](docs/debian13.md) |
| Debian 13 from the NAND (UBIFS, 2.8 GB) | works, the default system on our tablet since 2027-01-01; [what is not proven yet](docs/nand.md#what-is-not-proven) |
| USB host and RTL8188CUS Wi-Fi, SSH | works |
| Display 1024x600, backlight | works, plain framebuffer without 3D |
| Touchscreen FT5406 | works |
| Front camera GC0308 | works |
| Speakers | work; left and right, and headphones, not checked |
| Microphone | records, but quiet and with strong noise |
| Accelerometer MMA7660 | works, checked upright only |
| On-screen keyboard for the text console | works |
| ACT8931 readings, charger, power key, restart | works, see the [notes on restart](docs/drivers.md#power-partly-on-the-board) |
| NAND | reading works; writing with UBI and UBIFS works in one area, and only in builds with `NAND_AREA=yes` |
| Start from the RAM of the 3.0 kernel | works |
| Start from the NAND at power-on | works: 6.1 in `boot`, 3.0 as the spare in `recovery` |
| Power off | emulator only |
| Start by our own SD card loader | emulator only |
| Fix for a rare 3 minute freeze of the system timer (patch 0066) | in use, no freeze seen since; that it cures the fault is shown in the emulator only |
| UBIFS after a power cut during writing | emulator only |
| RTC, GPU, video codec, suspend, CPU frequency scaling | not done |

## Quick start

1. Read [docs/hardware.md](docs/hardware.md) and compare it with your board.
2. Build: `sh kernel/docker-build.sh`, or by hand as in [docs/building.md](docs/building.md).
3. Connect a serial console to UART2, 115200 8N1.
4. Start 6.1 from RAM: [docs/ram-boot.md](docs/ram-boot.md). A power cycle brings the old system back.

**On another RK2928 device** you can reuse `rk2928.dtsi` and most drivers. You need your own board file: the panel timing, GPIOs, touchscreen, camera and PMIC differ. Begin with `STAGE=0`, which needs only the UART. The RAM boot module fits one exact 3.0 kernel build and must be adapted.

## Documentation

| Document | About |
|---|---|
| [hardware.md](docs/hardware.md) | addresses, interrupts, pins, and why `rk3xxx.dtsi` must not be used |
| [boot-chain.md](docs/boot-chain.md) | BootROM boot order, loader 1.24, ID block format |
| [building.md](docs/building.md) | build, stages, root file system |
| [ram-boot.md](docs/ram-boot.md) | start 6.1 from the running 3.0 kernel |
| [nand-boot.md](docs/nand-boot.md) | 6.1 as the main system in the NAND, and the ways back |
| [debian13.md](docs/debian13.md) | Debian 13 next to Debian 8, and the choice between them |
| [sd-loader.md](docs/sd-loader.md) | our own loader on an SD card |
| [drivers.md](docs/drivers.md) | patches, findings and traps for each driver |
| [nand.md](docs/nand.md) | NAND controller, chip, ECC trap, UBIFS, Debian in the NAND |
| [emulation.md](docs/emulation.md) | QEMU and Unicorn models |

## Folders

| Folder | Content |
|---|---|
| `patches/` | patches for Linux v6.1.197 |
| `dts/` | the resulting device trees, for reading |
| `kernel/` | build scripts, initramfs, test programs, Wi-Fi firmware |
| `ram-boot/` | the RAM boot module and its script |
| `nand/` | copy tools, the image for the NAND |
| `debian13/` | scripts that build and install Debian 13 |
| `sd-loader/` | SD card loader |
| `camera/`, `bootrom/` | small tools for the factory 3.0 kernel |
| `emulation/` | models and scripts |
| `logs/` | console logs from the board, with network addresses removed |

## What is not here

No factory firmware, loader, BootROM dump or NAND copy: that code belongs to Rockchip and the tablet's maker, and a NAND copy holds private data. Scripts that need such files expect you to take them from your own device. There are no ready-made kernel images either, so please build your own.

## License

GPL-2.0, see [LICENSE](LICENSE). Files with their own SPDX line keep that license; the QEMU models are GPL-2.0-or-later. The Realtek firmware in `kernel/firmware/` is under [its own license](kernel/firmware/LICENCE.rtlwifi-firmware.txt) from linux-firmware. The glyphs in `kernel/font.h` are made from DejaVu Sans, which has [its own free license](https://dejavu-fonts.github.io/License.html).

Much of the code and text was written with Claude, an AI model by Anthropic, and tested on the tablet by its owner.
