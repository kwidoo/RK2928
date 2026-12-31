# Linux 6.1 from the NAND recovery partition

> **Warning.** This writes to the NAND. It worked on our tablet, once. A power cut on a worn chip can destroy more than the partition being written, and we have no tested way to repair a damaged loader. Start from RAM first ([ram-boot.md](ram-boot.md)), have a UART console connected and keep a stable supply.

## Result

6.1 is in `recovery`, the factory 3.0 kernel stays in `boot`. An ordinary power-on still starts 3.0. 6.1 starts once after `reboot recovery`, and the next restart is 3.0 again. On our board the image was written, read back identical, and started once: display, camera, Wi-Fi and SSH worked. Log: [`logs/board-recovery-write-and-first-start.log`](../logs/board-recovery-write-and-first-start.log).

## The image

`nand/recovery/build.sh out/zImage-dtb out` makes `rec61.img`:

- Android boot image header with a page of 16384 and kernel address 0x60408000. The SHA-1 is computed the way loader 1.24 does it ([`mkrecovery.py`](../nand/recovery/mkrecovery.py)); no signature is needed.
- The first 4 KiB of the kernel is [`prep.c`](../nand/recovery/prep.c). It sets the clocks and pads that the 3.0 kernel would have set. Without it the display clock is 24 MHz instead of 74.25.
- The size limit is about 10 MB, not the 4 MiB of the RAM method.

The pad and clock values in `prep.c` are those of the R104. **Change them for any other board.**

## Writing it over USB

This is the ordinary way, with [rkflashtool](https://github.com/linux-rockchip/rkflashtool) and the tablet in the loader's USB mode:

```sh
rkflashtool p > parameter.txt                 # partition table: check that recovery is where you expect it
rkflashtool r recovery > recovery-backup.img
rkflashtool r boot > boot-backup.img          # check it against your factory image
rkflashtool w recovery < rec61.img
rkflashtool r recovery > recovery-check.img   # compare its start with rec61.img
rkflashtool r boot > boot-check.img           # must be unchanged
rkflashtool b
```

- Never use the erase command `rkflashtool e` or the "LowerFormat" function of the Windows tools: that removes all partitions with the 3.0 kernel.
- Stop if the UART shows `LowFormat`, if `boot` differs from what you expect, or if the check fails twice.
- We tested this procedure for 6.1 only in the emulator, because our tablet did not show up over USB that day. Factory images had been written to the same tablet this way before.

## Writing it without a cable

[`nand/recovery/cable-free/`](../nand/recovery/cable-free/) is what we really used. It starts the factory loader 1.24 from the RAM of the tablet and lets the loader's own code write the partition. **It is published as a reference, not as a tool to run.** It patches fixed addresses in one loader build and has checksums for one tablet's partitions.

- Every place in the loader that sends an erase or program command to the chip goes through a guard. It allows erase blocks 40 and 41 (the recovery partition of this tablet) and stops on anything else, including the loader's automatic format.
- Before writing, it compares the sums of `parameter`, `boot` and the image in RAM. Afterwards it reads everything back.
- It needs a loader and factory images from your own tablet. They are not in this repository.
- On the board, the final restart hangs after the result is printed. Power off by hand.

## Rules for the recovery flag

`reboot recovery` from 3.0 sets GRF 0x200081d8/0x200081dc to `0x5242c303`, and the loader clears it at once. Do **not** write `boot-recovery` to the `misc` partition: that request stays, and the tablet would start recovery every time.
