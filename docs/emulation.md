# Emulation

There is no RK2928 in mainline QEMU. We wrote test models to try dangerous steps before the board. They only know what we know about the chip: a wrong address in both the model and the driver goes unnoticed. ECC and scrambler data in the NAND model are made up.

## QEMU models

For QEMU 8.2.2. Both register the machine `rk2928`, so build one at a time.

| File | Models |
|---|---|
| [`rk2928-display-camera.c`](../emulation/qemu/rk2928-display-camera.c) | CPU, GIC, timers, UART, SD card, USB host, display, touchscreen, camera, sound, accelerometer, button ADC, BootROM start |
| [`rk2928-power-nand.c`](../emulation/qemu/rk2928-power-nand.c) with `rk2928-nand.c` | the same base with display, PMIC, battery, keys and NAND, but no touchscreen or camera |

```sh
cp emulation/qemu/rk2928-nand.c qemu-8.2.2/hw/arm/
cp emulation/qemu/rk2928-display-camera.c qemu-8.2.2/hw/arm/rk2928.c      # or rk2928-power-nand.c
cd qemu-8.2.2
patch -p1 < ../emulation/qemu/hcd-dwc2-rk2928.patch                       # USB host: ID pin delay after a reset, access with the clock off
# in hw/arm/meson.build add:
#   arm_ss.add(when: 'CONFIG_ZYNQ', if_true: files('rk2928.c'))
mkdir build && cd build
../configure --target-list=arm-softmmu --without-default-features --enable-tcg --enable-fdt
ninja qemu-system-arm
```

Start a kernel and run commands in its shell. Stage 0 needs no card:

```sh
STAGE=0 sh kernel/build.sh linux busybox out0
QEMU=.../qemu-system-arm START="shell on console" python3 emulation/scripts/emu.py test out0/zImage-dtb 60 'uname -a' 'cat /proc/interrupts'
```

The console goes to `test.log`. Both models were built this way and started stages 0, 6 and 7 (6 and 7 up to the check for an SD card). Without a card, `START="type r104-shell" PRE=r104-shell` opens a shell there. `CARD=image` adds an SD card image. The `getenv()` calls in the C files show the other switches, such as `RK2928_LCDC=prefix` (screenshots), `RK2928_TOUCH=seconds`, `RK2928_TCTL=fifo` (scripted touches and keys), `RK2928_ACCEL=x,y,z`, `RK2928_SND=prefix` (what the speaker plays), `R104_KEY=n` (a key held at power-on), `R104_NAND=file` and `R104_NAND_CUT=n` (power cut).

[`mk30.py`](../emulation/scripts/mk30.py) builds a RAM image of the factory 3.0 kernel with an initramfs, to test the RAM boot module. You need the kernel and its `kallsyms` from your own firmware.

## Loader and BootROM in Unicorn

These run your own loader or ROM code (`pip install unicorn`):

| Script | Runs |
|---|---|
| `rk_rc4.py` | decrypts a loader part: `rk_rc4.py in out sector` |
| `emu_loader_sd.py` | loader 1.24 with an SD card image |
| `emu_loader_part.py` | loader 1.24 with partition files: which image it picks, and when it refuses |
| `emurom.py` | the BootROM with a silent NAND and an SD card image |
| `emu_rk2928.py` | the first messages of a 6.1 kernel, no interrupts |

The hook addresses fit loader 1.24 of 2012-12-25 only.
