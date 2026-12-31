# Drivers and what we learned

All results are from the R104. "Board" means that it was seen on the real tablet, "emulator" that it was only tested in our QEMU model.

## Patches

| Patch | Content |
|---|---|
| 0001, 0002 | `rk2928.dtsi`, the R104 board file, decompressor output on UART2 |
| 0003 | `clk-rk2928.c`, clock and reset driver |
| 0004 | `CONFIG_MMC_FORCE_READONLY`: the kernel refuses all commands that change the card |
| 0005, 0006 | SD card and Debian root in the device tree and configuration |
| 0007 to 0009, 0014 | USB host PHY and dwc2 fixes |
| 0010 | `rk2928fb`, display controller and LVDS |
| 0011 | RK2928 support in `i2c-rk3x` |
| 0012 | ACT8931, battery, keys, power off, restart |
| 0013, 0015 | touchscreen and stage 5 |
| 0020 to 0025 | NAND, see [nand.md](nand.md) |
| 0030 to 0034 | camera interface, GC0308, stage 6 |
| 0035, 0036 | backlight behaviour at restart |

These patches are made for this board and are not in the form that the kernel maintainers ask for.

## Clocks and SD card (board)

- The clock driver only reads the PLLs and the CPU, bus and memory clocks. It keeps what the earlier boot stage set, and `clk_ignore_unused` is on the command line.
- The SD controller runs at 37.125 MHz with PIO. Reading 32 MiB takes 2.4 s, about 13 MB/s.

## USB host and Wi-Fi (board)

RTL8188CUS works with `rtl8192cu`: 72 Mbit/s link, about 3 MB/s over SSH. It took three attempts to get there:

- The PHY needs its clock during bus suspend (patch 0008).
- **The host-only dwc2 core still follows the ID pin.** After each core reset it goes to device mode for a while, and the driver does not wait. The port then sees the module but cannot enable it (`Cannot enable`, `connect-debounce failed`). The factory driver sets ForceHstMode after every reset and waits about 100 ms. Patch 0009 does the same. The register to look at is `GOTGCTL`: 0x002d0000 is wrong, 0x002c0000 is right.
- **Restart hung** until the clock and PHY stayed on at shutdown (patch 0014).

## Display (board)

- 1024x600, 32 bit, `/dev/fb0` and a text console. One fixed mode, a simple fbdev driver, no DRM and no GPU.
- The backlight uses the normal `pwm-rockchip` and `pwm-backlight` drivers. The PWM is active low and the block cannot invert, so the brightness table runs downwards.
- The driver does not switch the panel supply (LDO4) on. It relies on the state left by the loader or the 3.0 kernel.

## Touchscreen (board)

- FT5406 with the mainline `edt-ft5x06` driver, no changes. Axes are right without swapping, two fingers were tested.
- I2C needs the newer controller to be selected in GRF 0x144 (patch 0011).

## Camera (board)

- GC0308, 640x480, NV12/NV21/NV16/NV61, about 8 to 16 frames per second depending on light.
- The sensor's register table is the one of the factory kernel, so the picture has the vendor's tuning.
- **Pink picture with a fine grid:** bit 4 of sensor register 0x14 sets the colour order. The register reads back as 0 right after a write, so read-modify-write breaks it. Write the full value.
- The factory kernel also probes for the SP2518, GT2005 and GC2035 rear cameras. None is fitted on our tablet.

## Power (partly on the board)

- **Voltages are read only.** The driver cannot change or switch any rail. The factory driver's voltage table has one extra entry (2.85 V), so rails above 2.8 V are probably 0.1 V higher than the 3.0 kernel says: vcc_io 3.3 V rather than 3.2 V, for example. We have not measured this. Do not copy voltages from 3.0 logs into a device tree.
- Restart works on the board. The sequence is the factory one (GRF OS_REG4 to 6, CRU 0x40, then 0xeca8 to CRU 0x104).
- Power off was only tested in the emulator.
- Battery percentage is a rough value from the ADC and the 3.0 tables. There is **no automatic power off at low battery**.
- On our tablet, with a dead battery, restart hung three times around the moment when the backlight was switched off. The cause is not proven; the supply is suspected. Patch 0036 keeps the backlight at its lowest level instead. After that, one restart was tried and it worked.

## Not done

Sound, accelerometer, RTC, GPU, video codec, HDMI, USB OTG port, suspend, CPU frequency scaling, HIGHMEM (768 MiB of 1 GiB is used).
