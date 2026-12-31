# Building

Base: Linux v6.1.197, commit `711867e49b17461b56324210dc09b65cd7417bb8`, plus all files in [`patches/`](../patches/) in the order of their numbers.

## With Docker

```sh
sh kernel/docker-build.sh        # the result goes to out/
```

## By hand

You need `arm-linux-gnueabihf-gcc` with the armhf C library, `flex`, `bison`, the OpenSSL headers (`libssl-dev`), `bc`, `cpio`, `perl` and `python3`. `fetch-busybox.sh` also needs `ar` and `zstd`.

```sh
git clone --depth 1 -b v6.1.197 https://github.com/gregkh/linux && cd linux
for p in ../patches/*.patch; do patch -p1 < "$p"; done && cd ..
sh kernel/fetch-busybox.sh busybox
sh kernel/build.sh linux busybox out                       # out/zImage-dtb
sh ram-boot/build.sh out/zImage-dtb out/r104_boot.ko       # to start from RAM
sh nand/recovery/build.sh out/zImage-dtb out               # out/rec61.img, for the recovery partition
```

`build.sh` starts from `allnoconfig` and stops if Kconfig drops any line of the configuration.

## Stages

Each stage adds one part, so a problem can be narrowed down. Choose one with `STAGE=n`; the default is 6. The configurations come from the patches (`arch/arm/configs/rk2928_r104_stage*.config`).

| Stage | Adds |
|---|---|
| 0 | UART, timers, GIC, busybox shell from the initramfs. No storage, no network |
| 1 | clock driver, SD card, read-only |
| 2 | Debian from the SD card |
| 3 | USB host, RTL8188CUS Wi-Fi |
| 4 | display and backlight |
| power | PMIC readings, battery, keys, restart, power off |
| 5 | stage 4, touchscreen and power |
| 6 | stage 5, camera and read-only NAND |

The device tree is shared by all stages and always describes the whole board.

## What the initramfs expects

- Stages 2 and later mount `/dev/mmcblk0p2` as ext4 with `ro,noload` and start `/sbin/init` from it. All changes go to a RAM overlay and are lost at power off. We used Debian 8 (armhf) with sysvinit; a systemd root file system has not been tried.
- The kernel refuses every command that would change the card (`CONFIG_MMC_FORCE_READONLY`, patch 0004). For normal use, turn this option off and write your own `init`.
- Wi-Fi settings come from the Debian on your card. Nothing is stored in the image.
- In stages 2 to 5 the serial console accepts only the phrase `r104-login` before it shows a login prompt. In stage 6 there is an ordinary login prompt after the self-check. This is protection against noise on the UART line.

Helper commands in stage 6: `/r104/screen`, `/r104/touch 60`, `/r104/cam live 60`, `/r104/power`, `/r104/nand info`, `/r104/restart`.
