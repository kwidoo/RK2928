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
| 0037, 0039 | stage 6 options: uinput, restart 10 s after a panic |
| 0038, 0060 | restart into the recovery partition |
| 0040 to 0043, 0063, 0064 | sound, smaller image |
| 0050, 0051 | accelerometer |
| 0061, 0062 | writable SD card, stage 7 |
| 0065 | the clock of the PWM block stays on |
| 0066 | timer fix |
| 0067 to 0073 | NAND for UBI: SLC mode, write area, timing, see [nand.md](nand.md#ubi-and-ubifs) |
| 0074 | stage 13 |

These patches are made for this board and are not in the form that the kernel maintainers ask for.

## Clocks and SD card (board)

- The clock driver only reads the PLLs and the CPU, bus and memory clocks. It keeps what the earlier boot stage set, and `clk_ignore_unused` is on the command line.
- The SD controller runs at 37.125 MHz with PIO. Reading 32 MiB takes 2.4 s, about 13 MB/s.
- Writing works (stage 7): 202 files, 34 MB, were the same after a restart into 3.0, and fsck found nothing. In the emulator the file system survived 16 power cuts. A power cut with a real card has not been tried.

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

## Sound (board)

- The codec is inside the RK2928. Data goes over I2S and the PL330. Patch 0041 is a new codec driver, written after the factory kernel's register sequence.
- The speakers work, without late periods. Left and right have not been checked on the board, and neither have headphones.
- The hardware path has no playback volume. Use `softvol` in ALSA; our test program scales the samples.
- **Do not select the I2S pads in pinctrl.** GPIO1_A1 is one of them, and it holds the board power.
- **The microphone is poor:** only the right channel carries a signal, quiet and with strong noise. Not solved.

## Accelerometer (board)

- MMA7660 with the mainline IIO driver; patch 0050 adds the mount matrix. The tablet standing upright is recognised. The signs of x and z have not been checked on the board.
- With it the ADC moves from `iio:device0` to `iio:device1`. Look IIO devices up by name, not by number.

## On-screen keyboard (board)

[`kernel/r104-kbd.c`](../kernel/r104-kbd.c) draws a keyboard on the framebuffer for the text console, without X. Swipe up from the lower edge or press "volume up" to show it; the console gets shorter meanwhile. It types with `TIOCSTI`, so it needs root and works only in the text console. English layout only.

## Timer

The system timer of the RK2928 sometimes misses a restart. The next interrupt then comes 179 s later: `sleep`, uptime and load stand still for about three minutes and go on by themselves, while SSH still answers. We saw this once on the board ([log](../logs/board-timer-freeze.txt)). Patch 0066 reads the counter back and tries again, as the factory kernel does. In the emulator this cures the fault. On the board every kernel since 2027-01-01 16:00 has the patch and we have seen no freeze, but the fault is rare, so this proves little. If a kernel without it freezes, wait four minutes before you remove power.

## Power (partly on the board)

- **Voltages are read only.** The driver cannot change or switch any rail. The factory driver's voltage table has one extra entry (2.85 V), so rails above 2.8 V are probably 0.1 V higher than the 3.0 kernel says: vcc_io 3.3 V rather than 3.2 V, for example. We have not measured this. Do not copy voltages from 3.0 logs into a device tree.
- **PWM2 on GPIO0_D4 sets the voltage of the core logic.** All PWMs share one clock gate. Patch 0065 keeps it open, or switching the backlight off can hang the board. See [nand-boot.md](nand-boot.md#what-the-start-code-must-do).
- Never raise the CPU clock above what the boot stage set without voltage control.
- Restart works on the board. The sequence is the factory one (GRF OS_REG4 to 6, CRU 0x40, then 0xeca8 to CRU 0x104).
- Power off was only tested in the emulator.
- Battery percentage is a rough value from the ADC and the 3.0 tables. There is **no automatic power off at low battery**.
- On our tablet, with a dead battery, restart hung three times around the moment when the backlight was switched off. The cause is not proven; the supply is suspected. Patch 0036 keeps the backlight at its lowest level instead. Later restarts worked, six of them in a row. The PWM clock gate (0065) may have been the real cause; that is a guess.

## Not done

RTC, GPU, video codec, HDMI, USB OTG port, suspend, CPU frequency scaling, HIGHMEM (768 MiB of 1 GiB is used).
