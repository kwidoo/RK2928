# Starting Linux 6.1 from RAM

**Works on the board.** This is the safest way to try 6.1: starting it writes nothing to the NAND or the SD card, and a power cycle brings the old system back. Stages up to 6 never write to the card. Stages 7 and 13 use it as a normal disk. Stage 13 with `NAND_AREA=yes` can also write to one area of the NAND.

## How it works

`r104_boot.ko` is a module for the factory kernel with a complete 6.1 `zImage-dtb` inside.

1. `insmod` copies the image to free RAM and replaces `arm_pm_restart`. The tablet keeps working.
2. An ordinary `reboot` stops services, unmounts file systems and shuts the devices down.
3. Instead of the reset, the module turns off the MMU and caches, resets DMA masters, timers and the GIC, copies the image to 0x60408000, checks its sum and jumps.

Two steps are easy to miss if you write your own version:

- The 3.0 kernel moves both timers from 24 MHz to 148 MHz. Without going back to 24 MHz, time in 6.1 runs about 6 times too fast.
- The 3.0 kernel uses FIQs and changes the GIC groups. Without resetting the groups, 6.1 gets no timer interrupt and hangs.

## What you need

- A root shell on the tablet under the factory kernel, over SSH, with `/tmp` in RAM. We ran Debian 8 from an SD card on top of the 3.0 kernel.
- If 3.0 is already in the recovery partition, go to it first with `/r104/restart 3.0`.
- A serial console on UART2 (115200). Without it you cannot see why a start failed.
- **The same kernel build:** `3.0.36+ #185 PREEMPT`. The layout of `struct module`, the vermagic and the physical addresses in `r104_boot.c` and `tramp.S` belong to this build. For another kernel, take the offsets from a module of your own firmware and check that `setup_mm_for_reboot`, `v7_flush_kern_cache_all` and `l2x0_disable` are in `/proc/kallsyms`.

## Steps

```sh
export TABLET=root@<address>
sh ram-boot/start.sh out/r104_boot.ko check    # reads only
sh ram-boot/start.sh out/r104_boot.ko load     # expect "r104_boot: ready"
sh ram-boot/start.sh out/r104_boot.ko go       # reboots into 6.1
```

`cancel` instead of `go` unloads the module, and reboot works as before.

| UART line | Meaning |
|---|---|
| `R104-RAMBOOT: old kernel stopped, copying` | the MMU and caches are off |
| `R104-RAMBOOT: image verified, jump` | the copy is right |
| `R104-RAMBOOT: BAD COPY` | the image is damaged, nothing was started: power off |
| `Booting Linux on physical CPU 0x0` | 6.1 is running |
| `R104-STAGE6: OK, self-check finished` | the end of the self-check, `R104-MAIN` in stages 7 and 13 |

The image must fit in 4 MiB, the largest block that the 3.0 kernel can allocate. Stage 7 takes about 3.7 MB, stage 13 with `NAND_AREA=yes` 3.94 MB. The NAND partitions do not have this limit.

A real log: [`logs/board-first-boot.log`](../logs/board-first-boot.log).

The published `start.sh` is a general version of the script that we used on the tablet. The commands are the same, but this version itself has not been run against a tablet.
