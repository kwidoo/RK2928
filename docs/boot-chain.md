# How the RK2928 boots

## 1. BootROM

We read the 16 KiB BootROM at 0x10100000 from a running board ([`bootrom/romread.c`](../bootrom/romread.c)) and disassembled it. The dump is not in this repository, because it is Rockchip's code. The program lets you read your own: `romread dump > bootrom.bin` as root under the factory 3.0 kernel.

The ROM looks for an ID block that starts with `0xfcdc8c3b` (this is `0x0ff0aa55` after RC4) in this order:

| # | Medium | Where |
|---|---|---|
| 1 | NAND, 0x10500000 | up to 50 blocks |
| 2 | SPI NOR, 0x20074000, GPIO1_B0 to B3, read command 0x03 | 13 places from 0 to 8 MiB |
| 3 | SPI NAND on the same pins, commands 0x13, 0x0f, 0x03 | 13 places |
| 4 | **SD card on SDMMC0** | LBA 64, 1088, 2112, 3136, 4160 |
| 5 | eMMC at 0x1021c000, then USB or UART2 download | |

Only the NAND path has been seen on a real board. The rest is read from the code.

- No answer from the NAND (ID byte 00, ff, 0f or f0): the ROM goes on to the next medium.
- No tag, an unreadable sector, no `RK30` magic or a DDR init error: the ROM tries the next place.
- The loader itself has **no checksum**. If it is read with wrong bits, the ROM jumps to it and hangs.

ID block format: 512-byte sectors, each encrypted with RC4 and the public Rockchip key. Offset 0x0c holds the start of the data, 0x1fa the end of the DDR init and 0x1fc the end of the loader, all in sectors. The DDR init goes to 0x10080800 and starts with `RK30`. The loader goes to 0x60000000.

## 2. Factory loader 1.24 (2012-12-25)

- Starts the kernel at 0x60408000 with r0 = 0, r1 = 2928, r2 = 0x60000800, interrupts masked and L2 off.
- Passes only ATAG_CORE, ATAG_CMDLINE and ATAG_NONE: no memory size, no initrd tag, no device tree. A device tree **appended to the zImage** works.
- `boot.img` is checked by SHA-1, `parameter` and `kernel.img` by CRC. No signature is required (`unsigned!`, `SecureBootEn = 0`).
- Raises the power hold pin just before the jump.
- Starts the `recovery` partition instead of `boot` when GRF 0x200081d8/0x200081dc hold `0x5242c303`, and clears that mark at once. `reboot recovery` from the 3.0 kernel sets it.
- There is no way to load a kernel into RAM over USB and start it: command 0x19 only stores the address.

### Loader 1.24 and SD cards

The loader can take `parameter` and `boot.img` from an SD card if sector 64 holds an ID block tag and offset 0x68 of sector 65 is 1 (`run on sd0`). This works in emulation. **It failed on the real board:**

- The loader sees the card only after a warm `reboot`, not after a cold power-on.
- It printed `FwPartOffset=2000` and `run on sd0`, then all 8 reads of `parameter` failed with `SDM_Read FLT_ERROR ... iret = 400` (card busy), and it went to RockUsb mode.

We did not find the cause. [`make_sd_image.py`](../emulation/loader/make_sd_image.py) makes such images if you want to try on another board. Use a spare card: with the tag on the card every warm reboot ends in RockUsb mode.

## 3. Ways to start Linux 6.1

| Way | State | Notes |
|---|---|---|
| [From the RAM of the running 3.0 kernel](ram-boot.md) | works on the board | writes nothing, one start at a time, start here |
| [From the NAND recovery partition](recovery-boot.md) | works on the board, started once | writes to the NAND |
| [Own loader on an SD card](sd-loader.md) | emulator only | needs a NAND that does not answer |
| kexec from 3.0 | impossible | `sys_kexec_load` is not built in |
