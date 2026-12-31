# Our own SD card loader

**Emulator only, never run on a board.** The idea: the BootROM itself can boot from an SD card, so 6.1 could start without the NAND, the factory loader or the 3.0 kernel. Useful for a board whose NAND is dead or removed.

## Layout on the card

| Sector | Content |
|---|---|
| 64 | must stay empty: the factory loader in the NAND reads this one |
| 1088 | ID block, DDR init, our loader (the second place where the BootROM looks) |
| 2047 | header: magic, first sector, length, sum and address of the kernel |
| 16384 | `zImage-dtb` |

The sectors must not belong to a file system. On our layout they lie in the reserved area of the first FAT partition.

## Building

```sh
sh sd-loader/build.sh out
python3 sd-loader/make_card.py out/loader.bin FlashData out/zImage-dtb out/card
```

`FlashData` is the 4 KiB DDR init of loader 1.24. It is Rockchip's code and belongs to your board's memory chips, so extract it from your own firmware. `make_card.py` only creates files and prints where each goes; it never opens a device.

## What the loader does

Keeps the power hold pin high, sets up UART2 and the clocks, reads the kernel with the BootROM's own SD routine (0x1238), checks the sum, sets the pads and jumps. On any error it prints a line that starts with `R104-SD:` and returns to the BootROM, which goes on to USB mode.

## What nobody has checked

- Whether the card slot has power at a cold start. The factory loader does not see a card then, which is a bad sign.
- Whether the PMIC defaults are enough for the panel and the camera without the 3.0 kernel.
- How to keep a working NAND silent, so that the BootROM reaches the card.

For the same reason, an SPI NOR chip on GPIO1_B0 to B3 might also work: the BootROM looks there before the SD card. That is read from the ROM code only.
