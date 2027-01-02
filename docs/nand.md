# NAND on Linux 6.1

> **Warning.** The loader and the factory kernel live in this NAND. If you damage blocks 0 to 11, the tablet will not start, and we have never tested recovery through MaskROM. Stages 6, 7 and 13 are read-only on purpose. Only stage 13 with `NAND_AREA=yes` can write, and **the area in our board file is right for our tablet only**. Do not build it for another tablet before you have changed the numbers, made a full copy and tested a way back.

## Status

| What | State |
|---|---|
| Reading with ECC, read-retry, OOB | works on the board |
| Erase and write with ECC and scrambler | works on the board |
| UBI and UBIFS in SLC mode, 2.8 GB | works on the board |
| Debian 13 with its root in the NAND | works on the board, the default system |
| Power cuts during writing | emulator only |
| A block that fails during writing | emulator only |
| Android partitions | not possible: they sit on Rockchip's own translation layer (FTL 4.38), and 6.1 has no driver for it |

The base is the mainline `rockchip-nand-controller` driver. The patches add the clock (0020), this Hynix chip with its read-retry table (0021), scrambler, erased pages, delays and raw access (0022), the read-only build option (0023), the device tree (0024) and the BCH fix (0025). Patches 0067 to 0073 are for [UBI](#ubi-and-ubifs).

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

## Why the normal builds cannot write

1. The write and erase code is not compiled in, and there is no block device, UBI or FTL.
2. The driver lets only a list of read commands through to the chip.
3. The WP# pin stays active, so the chip itself refuses.
4. No bad block table is searched for or created. The mainline driver can write one at its first probe.

## First writes from 6.1

Before UBI we tried two empty blocks of the real chip. Log: [`logs/board-nand-first-writes.txt`](../logs/board-nand-first-writes.txt).

| Block | Written | Wrong or unreadable pages | Corrected bits per page (limit 320) |
|---|---|---|---|
| 1781 | all 256 pages | 0 | mean 2.5 to 12, highest 23 |
| 1914 | the 128 lower pages, as UBI does in SLC mode | 0 | mean about 0, highest 2 |

- Erasing a block takes 5 ms, writing a page 2.1 to 2.7 ms. The data was the same after a restart.
- About 12,000 other pages were compared before and after, and none had changed. The loader, 6.1 and 3.0 still started.

The patch and the program of this test are in the history of this repository (commit `89b90bf`, `nand/trial/`).

## UBI and UBIFS

Build: `STAGE=13 NAND_AREA=yes sh kernel/docker-build.sh`.

| Patch | Content |
|---|---|
| 0067 | fixes a mistake in Linux 6.1: in SLC mode, reading stopped at the first page that cannot be corrected. Without it UBIFS did not mount in 7 of 8 power cut tests |
| 0068 | the real page pairs of this chip, needed for SLC mode |
| 0069 | `CONFIG_MTD_NAND_ROCKCHIP_AREA`: erase and write only in the blocks named in the device tree, never below 640 or from 3828 on. WP# is released only during one call |
| 0070 | the area, the bad blocks and the partition `debian` in the board file |
| 0071 | `rk2928_r104_ubi.config` |
| 0072 | reads only the start of a page when that is enough, for a faster attach |
| 0073 | faster chip timing (mode 4) |

SLC mode uses only the lower pages, so half of the space is lost, but a power cut cannot damage data that was written earlier. Blocks 640 to 3827 give 2.8 GB. That is where Android kept its system and user data.

**For another tablet change these in the board file:** `rockchip,write-blocks` (first block and number of blocks) and `rockchip,bad-blocks`. Take them from your own partition table and your own full read of the chip. The limits 640 and 3828 are also in the driver, so that a wrong device tree cannot reach the loader, `boot` or `recovery`. The driver does not use the factory bad block marks, because the vendor software keeps its own data in that part of the page. So the list in the board file is all it knows.

Results on the board ([log](../logs/board-nand-ubifs.txt)):

- 3178 blocks were erased without a failure; the other 10 of the area are bad.
- Attach takes 3.1 s. Reading runs at 6 MB/s, writing at 3.6 MB/s.
- 33,015 pages with data: none unreadable, 0.23 corrected bits per page on average, 9 at most. The limit is 320.
- 12,539 pages outside the area were compared before and after: nothing changed. Four pages in blocks 24, 25 and 28 can be read at one time and not at another; they did so before our writes too.

## Debian in the NAND

On our tablet Debian 13 has run from the UBIFS volume `ubi0:debian` by default since 2027-01-01. Debian 13 on the card stays as a second copy, and 3.0 in `recovery` as the spare system. Log: [`logs/board-nand-debian-starts.txt`](../logs/board-nand-debian-starts.txt).

- The copy took 153 s for 473 MiB. It uses 186 MB of 2.8 GB. All of about 10,000 files were the same.
- These worked on the board: three normal restarts from the NAND, going back to the card and to 3.0, and a start without an SD card.

### Steps

You need Debian 13 on the card first, see [debian13.md](debian13.md).

> **`copy` erases the whole area, with all old Android data. There is no way back, except from your own copy of the NAND.**

1. Start the new kernel [from RAM](ram-boot.md), with Debian 13 from the card.
2. Run `/r104/to-nand check`. It writes nothing. Then run `/r104/to-nand copy YES`. It erases the area, copies, compares every file and compares the blocks outside the area. Wait for `DONE`.
3. Try one start from the NAND, still with the kernel from RAM: `/r104/system nand once`, then `/r104/restart 3.0`, and load the kernel again. Do not use a plain `reboot` here: an older kernel in `boot` does not know `nand` and starts Debian 8.
4. Write the kernel to `boot` as in [nand-boot.md](nand-boot.md), and then run `/r104/system nand`.

If the copy stops during the comparison, `/r104/to-nand finish YES` compares again without erasing, as long as the tablet has not been restarted. The copy on our tablet was made with an earlier version of the script, which stopped by mistake because of the modes of symbolic links. The published version has the fix.

`/r104/system 13` goes back to the card. If the volume in the NAND is damaged or the copy is not complete, the card is started instead (emulator).

- **Never load the factory module `rk292xnand_ko.ko` in 3.0 after this.** It takes blocks from the area and erases them.
- The copy in the NAND holds your Wi-Fi password, SSH keys and root password. Think of this before you give the tablet away.

### What is not proven

- **How long the data keeps.** The first check after a day was not done yet when this was written (2027-01-02).
- **Power cuts on the real chip.** In the emulator there were 14 cuts during writing to UBI, 4 with the system running from the NAND and 3 during `to-nand`. The next start was right each time, and every file saved with `sync` was whole.
- **A start from the NAND after the power was off.** We started without a card once, but did not note if the power had been off before.
- **Blocks that fail later.** UBI replaced a failing block in two emulator tests. The driver remembers such a block only until the restart; then it must be added to `rockchip,bad-blocks` by hand.

## Tools

- `/r104/ubi info | format YES | attach | mkvol | detach` with `NAND_AREA=yes` (source: [`kernel/r104-ubi.c`](../kernel/r104-ubi.c)). `format YES` erases the whole area.
- `/r104/nand-guard save FILE | compare FILE` takes sums of the pages outside the area and compares them later (source: [`kernel/r104-nand-guard.c`](../kernel/r104-nand-guard.c))
- `/r104/nand info | boot | sample N | page | dump` in stages 6, 7 and 13 (source: [`kernel/r104-nand.c`](../kernel/r104-nand.c))
- [`nand/tools/r104-nand-save.c`](../nand/tools/r104-nand-save.c) copies chosen blocks to standard output with the state of every page. [`unpack_save.py`](../nand/tools/unpack_save.py) reads the result.

```sh
arm-linux-gnueabihf-gcc -Os -static -s -D_GNU_SOURCE -D_LARGEFILE64_SOURCE -o r104-nand-save nand/tools/r104-nand-save.c
ssh root@<address> '/tmp/r104-nand-save save 0 1 2 3' > blocks.rec
```

Make such a copy of your own tablet before anything else, and keep it private: it holds user data.
