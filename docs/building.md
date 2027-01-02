# Building

Base: Linux v6.1.197, commit `711867e49b17461b56324210dc09b65cd7417bb8`, plus all files in [`patches/`](../patches/) in the order of their numbers.

## With Docker

```sh
sh kernel/docker-build.sh        # the result goes to out/
```

## By hand

You need `git`, `arm-linux-gnueabihf-gcc` with the armhf C library, `flex`, `bison`, the OpenSSL headers (`libssl-dev`), `bc`, `cpio`, `perl` and `python3`. `fetch-busybox.sh` also needs `ar` and `zstd`.

```sh
git clone --depth 1 -b v6.1.197 https://github.com/gregkh/linux && cd linux
for p in ../patches/*.patch; do patch -p1 < "$p"; done && cd ..
sh kernel/fetch-busybox.sh busybox
sh kernel/fetch-musl.sh musl                               # optional, makes the image smaller
MUSL=musl sh kernel/build.sh linux busybox out             # out/zImage-dtb
sh ram-boot/build.sh out/zImage-dtb out/r104_boot.ko       # to start from RAM
sh nand/recovery/build.sh out/zImage-dtb out boot          # out/boot61.img, for the NAND boot partition
```

`build.sh` starts from `allnoconfig` and stops if Kconfig drops any line of the configuration.

## Stages

Each stage adds one part, so a problem can be narrowed down. Choose one with `STAGE=n`; the default is 6, the last one that never writes to the SD card. The configurations come from the patches (`arch/arm/configs/rk2928_r104_stage*.config`).

| Stage | Adds |
|---|---|
| 0 | UART, timers, GIC, busybox shell from the initramfs. No storage, no network |
| 1 | clock driver, SD card, read-only |
| 2 | Debian from the SD card |
| 3 | USB host, RTL8188CUS Wi-Fi |
| 4 | display and backlight |
| power | PMIC readings, battery, keys, restart, power off |
| 5 | stage 4, touchscreen and power |
| 6 | stage 5, camera, read-only NAND, sound, accelerometer |
| 7 | stage 6 as a normal system: **the SD card is writable**, on-screen keyboard |
| 13 | stage 7 with a choice between Debian 8 and Debian 13, see [debian13.md](debian13.md) |
| 13 with `NAND_AREA=yes` | UBI and UBIFS, Debian 13 from the NAND. **This kernel can write to the NAND**, in one area. Read [nand.md](nand.md#ubi-and-ubifs) first: the area and the bad blocks in the board file are those of our tablet |

The device tree is shared by all stages and always describes the whole board.

## What the initramfs expects

- Stages 2 to 6 mount `/dev/mmcblk0p2` as ext4 with `ro,noload` and start `/sbin/init` from it. All changes go to a RAM overlay and are lost at power off. We used Debian 8 (armhf) with sysvinit; a systemd root file system has not been tried.
- In these stages the kernel refuses every command that would change the card (`CONFIG_MMC_FORCE_READONLY`, patch 0004).
- **Stages 7 and 13 write to the card**, as any Linux does. Make a backup first. The start runs fsck with automatic repair. The first one creates an empty directory `/r104`.
- In stages 7 and 13 our own versions of `/etc/fstab`, `inittab`, `modules`, `rc.local`, `securetty` and `default/rcS` lie over the files of the card, from RAM. The files on the card stay as 3.0 needs them. Changes that you make to these six files under 6.1 are lost at restart.
- Wi-Fi settings come from the Debian on your card. Nothing is stored in the image.
- In stages 2 to 5 the serial console accepts only the phrase `r104-login` before it shows a login prompt. From stage 6 on there is an ordinary login prompt after the self-check. This is protection against noise on the UART line.

Helper commands: `/r104/screen`, `/r104/touch 60`, `/r104/cam live 60`, `/r104/power`, `/r104/nand info`, `/r104/accel 30`, `/r104/sound sides 10`, `/r104/restart [3.0|off]`, in stages 7 and 13 `/r104/kbd toggle`, in stage 13 `/r104/system`, and with `NAND_AREA=yes` also `/r104/ubi info`, `/r104/nand-guard` and `/r104/to-nand check`.
