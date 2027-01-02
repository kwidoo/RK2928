# Linux 6.1 from the NAND

> **Warning.** This writes to the NAND. A power cut at the wrong moment can destroy more than the partition being written, and we have no tested way to repair a damaged loader. Start from RAM first ([ram-boot.md](ram-boot.md)), have a UART console connected and keep a stable supply.

## Result on our tablet

6.1 is in the `boot` partition and starts at every power-on. It was stage 7 at first; now it is stage 13 with `NAND_AREA=yes`, and [Debian 13 runs from the NAND](nand.md#debian-in-the-nand). The factory 3.0 kernel is in `recovery` as the spare system.

With the third version of the start code ([`prep.c`](../nand/recovery/prep.c)), six restarts in a row and then three starts after the power had been removed all worked, with SD card and Wi-Fi. Log: [`logs/board-main-system-starts.log`](../logs/board-main-system-starts.log). The published code builds the same `prep.bin`, byte for byte. Stage 13 kernels were written the same way later: 12 starts with Debian 13 from the card, one of them after a power cut, and the starts from the NAND in [`logs/board-nand-debian-starts.txt`](../logs/board-nand-debian-starts.txt).

## Ways back to 3.0

| Case | What to do |
|---|---|
| 6.1 works | `/r104/restart 3.0` |
| 6.1 panics | it restarts into 3.0 by itself after 10 s (emulator only) |
| 6.1 hangs | remove power, hold "volume up" or "back", power on. `prep.c` checks the key before Linux starts |
| `boot` is damaged | loader 1.24 starts `recovery` by itself (emulator only) |

"Volume down" at power-on starts the loader's USB mode. The next restart from 3.0 is 6.1 again.

**Do not put a kernel of stage 6 or later into `recovery`.** After a panic it asks the loader for `recovery`, so it would start itself again and again.

## The image

`nand/recovery/build.sh out/zImage-dtb out boot` makes `boot61.img`:

- Android boot image header with a page of 16384 and kernel address 0x60408000. The SHA-1 is computed the way loader 1.24 does it ([`mkrecovery.py`](../nand/recovery/mkrecovery.py)); no signature is needed.
- The first 4 KiB of the kernel is `prep.c`. It does what the 3.0 kernel had done before it started 6.1 from RAM.
- The size limit is about 10 MB, not the 4 MiB of the RAM method.

Without the word `boot` you get `rec61.img`, which does not look at the keys.

## What the start code must do

A kernel that starts well from RAM can still fail from the NAND, because the 3.0 kernel prepares more than one expects. Our first version started well in only 2 of 6 attempts. These are the causes we found:

1. **Logic voltage.** PWM2 on GPIO0_D4 sets the voltage of the core logic (`vdd_core`, 1.2 V under 3.0). After a reset the PWM stands still. `prep.c` starts it with the numbers of 3.0. Without this, 6.1 hung at random moments.
2. **One clock gate for all PWMs.** If the backlight PWM0 is off when Linux starts, `pwm-rockchip` closes the shared gate and PWM2 stops too. The board then hung at 0.36 s. `prep.c` starts PWM0 as well, and patch 0065 never closes the gate.
3. **LDOs of the ACT8931.** After power has been removed, their "on" bit is clear. The SD card then answers but never becomes ready (`card never left busy state`, error -110). A warm restart keeps the setting, so the fault shows only after a cold start. `prep.c` sets the values that 3.0 leaves.
4. **Display clock.** Without the right dividers it is 24 MHz instead of 74.25.
5. **Backlight.** It stays dark until Linux draws, or the panel shows white.

The pad, voltage and clock values are those of the R104. **Wrong PMIC or PWM values can damage a board. Change them for any other device.**

## Writing it over USB

This is the ordinary way, with [rkflashtool](https://github.com/linux-rockchip/rkflashtool) and the tablet in the loader's USB mode:

```sh
rkflashtool p > parameter.txt                 # partition table: check that boot and recovery are where you expect them
rkflashtool r recovery > recovery-backup.img
rkflashtool r boot > boot-backup.img          # check it against your factory image
rkflashtool w recovery < boot-backup.img      # the spare 3.0
rkflashtool r recovery > recovery-check.img   # must be equal. Start it once (see below) before you go on
rkflashtool w boot < boot61.img
rkflashtool r boot > boot-check.img           # compare its start with boot61.img
rkflashtool b
```

- Write `boot` only after 3.0 has really started from `recovery`. From 3.0, `reboot recovery` starts it once.
- Never use the erase command `rkflashtool e` or the "LowerFormat" function of the Windows tools: that removes all partitions.
- Stop if the UART shows `LowFormat`, or if a check fails twice. The loader does not report write errors, so always read back.
- **We have not used this procedure for 6.1**, because our tablet did not show up over USB. Factory images had been written to the same tablet this way before.

## Writing it without a cable

[`nand/recovery/cable-free/`](../nand/recovery/cable-free/) is what we really used. It starts the factory loader 1.24 from the RAM of the tablet and lets the loader's own code write the partition. **It is published as a reference, not as a tool to run.** It patches fixed addresses in one loader build and has checksums for one tablet's partitions.

| Mode of `mk.py` | What it does | Blocks it may erase |
|---|---|---|
| 0 | reads and compares only | none |
| 1 | copies 3.0 from `boot` to `recovery` | 40 to 45 |
| 2 | writes 6.1 to `boot`, only if `recovery` holds a good 3.0 | 32 and 33 |
| 3 | copies 3.0 back from `recovery` to `boot` | 32 to 37 |

- Every place in the loader that sends an erase or program command to the chip goes through a guard. It stops on anything outside these blocks, including the loader's automatic format.
- One partition holds a good 3.0 at any time.
- Blocks are filled to the end. In a block that is only partly written, the last page and the page 6 before it read badly.
- It needs a loader and factory images from your own tablet. They are not in this repository.
- In the emulator we cut the power 35 times during these writes. Each time either 3.0 or a complete 6.1 started, and writing again worked. On the real chip this has not been tried.

An older log, from the first write of stage 6 into `recovery`: [`logs/board-recovery-write-and-first-start.log`](../logs/board-recovery-write-and-first-start.log).

## Rules for the recovery flag

`reboot recovery` sets GRF 0x200081d8/0x200081dc to `0x5242c303`, and the loader clears it at once. In 6.1, patches 0038 and 0060 do the same. Do **not** write `boot-recovery` to the `misc` partition: that request stays, and the tablet would start recovery every time.
