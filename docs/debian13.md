# Debian 13 next to Debian 8

Debian 13 (armhf, sysvinit) lives in `/trixie` on the same SD card partition as Debian 8. From there it can be copied [into the NAND](nand.md#debian-in-the-nand). The factory 3.0 kernel cannot run it, because its glibc needs a newer kernel.

| Part | State |
|---|---|
| Two starts from RAM through 3.0: first with changes in RAM, then with a writable card | works on the board |
| SSH, apt (14 updates installed), HTTPS, network time, camera, sound, accelerometer, on-screen keyboard | works on the board |
| Debian 13 from the card as the default system at power-on | works on the board: 11 restarts in a row, with one change to Debian 8 and back |
| Power removed from the running system on the card | one try on the board: ext4 repaired its journal, no errors |
| Debian 13 in the NAND | works on the board, the default on our tablet now, see [nand.md](nand.md#debian-in-the-nand) |
| Wi-Fi | works on the board, with one flaw, see below |
| ffmpeg | not tested |

Wi-Fi sometimes misses the answer of the router at start: 3 times in about 46 starts, from the card and from the NAND alike. The start script then changes to the driver `rtl8xxxu`, and the network is there after about 2 minutes. We do not know the cause.

## Steps

Make a backup of your card first.

```sh
sh debian13/rootfs.sh base                     # Docker with armhf emulation; result in debian13/out/
STAGE=13 sh kernel/docker-build.sh
export TABLET=root@<address>                   # the tablet runs Debian 8 on 3.0
sh debian13/install.sh install                 # needs 2 GB free on the card
sh debian13/install.sh mark once ram           # one start, changes in RAM
sh ram-boot/start.sh out/r104_boot.ko load
sh ram-boot/start.sh out/r104_boot.ko go
```

- A stage 13 kernel is stage 7 with a choice of the system. It reads `/trixie/.r104-next`: `once` or `always`, and then optionally `ram`. With `NAND_AREA=yes` it also knows `nand`. Without this file, or if `/trixie` is not complete, it starts Debian 8. `once` is removed before the start, so after a failed start the next one is Debian 8 again.
- Under 6.1 the command `/r104/system` shows the choice. `/r104/system 13`, `8` or `nand` sets it, and `once` after it is for one start only. 3.0 always starts Debian 8.
- `rootfs.sh` makes a system without passwords, keys or Wi-Fi settings.
- `adapt.sh` runs on the tablet. It copies the Wi-Fi settings, the SSH keys and the root password from Debian 8. **After that `/trixie` holds your secrets, so do not share it.**
- udev of Debian 13 gives a USB Wi-Fi adapter a name made from its MAC address. `adapt.sh` turns this off, because the network settings expect `wlan0`.
- `install.sh` here is a general version of the script we used. The commands are the same, but this version itself has not been run against a tablet.
