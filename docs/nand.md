# NAND on Linux 6.1

> **Warning.** The loader and the factory kernel live in this NAND. If you damage blocks 0 to 11, the tablet will not start, and we have never tested recovery through MaskROM. The published configurations (stages 6, 7, 13) are read-only on purpose. Do not turn writing on unless you have a full copy and a tested way back.

## Status

| What | State |
|---|---|
| Reading with ECC, read-retry, OOB | works on the board |
| Erase and write with ECC and scrambler | works on the board, tried on two empty blocks |
| Bad block marks | emulator only |
| UBI, UBIFS | not done |
| Android partitions | not possible: they sit on Rockchip's own translation layer (FTL 4.38), and 6.1 has no driver for it |

The base is the mainline `rockchip-nand-controller` driver. The patches add the clock (0020), this Hynix chip with its read-retry table (0021), scrambler, erased pages, delays and raw access (0022), the read-only build option (0023), the device tree (0024) and the BCH fix (0025).

## Chip facts

- Hynix H27UCG8T2ATR-BC, ID `ad de 94 da 74`: 8 KiB pages + 640 bytes OOB, 256 pages per block (2 MiB), 4096 blocks, 8 GiB. Reports that give 16 KiB pages and 4 MiB blocks count two planes as one.
- ECC is 40 bits per 1 KiB, and 24 in the boot area.
- The loader uses only pages 0, 1, 2, 3, 6, 7, 10, 11 and so on of its blocks.
- The first spare 16-bit word of a page in the FTL area is the logical number of a 4 MiB block.
- The MLC pairs are not the `dist3` scheme of the kernel. Lower pages are 0, 1, and then every page with number mod 4 = 2 or 3, up to 251.
- 12 blocks out of 4084 are unreadable.
- Up to about 260 corrected bits in the worst pages written by the factory software. Almost all of them are in pages with number mod 4 = 2, and the neighbours are nearly clean, so this does not look like wear. Two blocks that the loader wrote again fell from 20 to 24 corrected bits per page to 6.5. Our guess, not proven: the chip needs scrambled data, and the factory software writes without a scrambler.
- In a block that is only partly written, the last page and the page 6 before it read badly. Fill blocks to the end.

## Trap: the BCH engine lies after an uncorrectable step

After one step that cannot be corrected, the RK2928 BCH engine puts the corrections of the **next** steps in the wrong places and still reports success. We saw up to 450 wrong bits in a page without any error.

- These do not help: the reset bit in BCHCTL, a reset through FLCTL, turning the BCH power off, reading without DMA.
- This always helps: decoding one step without a single bit error.

Patch 0025 does that by reading from the bus with no chip selected. The pull-ups give 0xff, and all 0xff is a valid code word for ECC 40. If that fails, the driver reads a known good page. Result on the board: 0 wrong pages out of 656 in six passes. Without the patch 12 to 25 pages were wrong.

If you use this controller with another kernel, check for the same problem.

## Why the default build cannot write

1. The write and erase code is not compiled in, and there is no block device, UBI or FTL.
2. The driver lets only a list of read commands through to the chip.
3. The WP# pin stays active, so the chip itself refuses.
4. No bad block table is searched for or created. The mainline driver can write one at its first probe.

## First writes from 6.1

[`nand/trial/`](../nand/trial/) holds a patch and a program for a first test on the real chip. Log: [`logs/board-nand-first-writes.txt`](../logs/board-nand-first-writes.txt).

| Block | Written | Wrong or unreadable pages | Corrected bits per page (limit 320) |
|---|---|---|---|
| 1781 | all 256 pages | 0 | mean 2.5 to 12, highest 23 |
| 1914 | the 128 lower pages, as UBI does in SLC mode | 0 | mean about 0, highest 2 |

- Erasing a block takes 5 ms, writing a page 2.1 to 2.7 ms. The data was the same after a restart.
- About 12,000 other pages were compared before and after, and none had changed. The loader, 6.1 and 3.0 still started.
- How the data keeps over weeks is not known yet.

**The block numbers are those of our tablet.** They were empty there and already given up by the factory software. On another chip they may hold data, so look for your own blocks and change the numbers in both files. The patch goes on top of `patches/`; build stage 7 with `EXTRA_CONFIG=nand/trial/trial.config`, start it from RAM and run the program by hand. It refuses every other block in three places, and WP# is released only during one call.

## Debian in the NAND

**Not finished.** The plan is UBI in SLC mode with UBIFS in the area of the old Android user data. It still needs a page pairing patch, UBI in the kernel and tests. So far only this is known, from the emulator: loader 1.24 still starts both systems when that area holds foreign data. The factory NAND module `rk292xnand_ko.ko` must then never be loaded in 3.0, because it erases blocks there.

## Tools

- `/r104/nand info | boot | sample N | page | dump` in stages 6, 7 and 13 (source: [`kernel/r104-nand.c`](../kernel/r104-nand.c))
- [`nand/tools/r104-nand-save.c`](../nand/tools/r104-nand-save.c) copies chosen blocks to standard output with the state of every page. [`unpack_save.py`](../nand/tools/unpack_save.py) reads the result.

```sh
arm-linux-gnueabihf-gcc -Os -static -s -D_GNU_SOURCE -D_LARGEFILE64_SOURCE -o r104-nand-save nand/tools/r104-nand-save.c
ssh root@<address> '/tmp/r104-nand-save save 0 1 2 3' > blocks.rec
```

Make such a copy of your own tablet before anything else, and keep it private: it holds user data.
