# RK2928 and GoClever R104: hardware notes

There is no public RK2928 manual that we know of. These notes come from four sources, marked in the tables:

- **B** seen on the board (kernel logs, register reads)
- **F** disassembly of the factory 3.0.36+ kernel and of loader 1.24 from this board
- **S** Rockchip's published 3.0 SDK (`arch/arm/mach-rk2928/`)
- **H** a guess that has not been checked

The device trees in [`dts/`](../dts/) hold the values that Linux 6.1 really uses.

## The board

| Part | What it is |
|---|---|
| SoC | Rockchip RK2928, one Cortex-A9 r3p0 core, PL310 L2 cache of 128 KiB |
| RAM | 1 GiB DDR3 at 0x60000000 |
| NAND | Hynix H27UCG8T2ATR-BC, 8 GiB MLC, ID `ad de 94 da 74` |
| PMIC | Active-Semi ACT8931, I2C0 address 0x5b |
| Panel | 1024x600 LVDS, PWM backlight |
| Touchscreen | FocalTech FT5406, I2C2 address 0x38 |
| Camera | GalaxyCore GC0308 (front, 640x480), I2C1 address 0x21 |
| Wi-Fi | Realtek RTL8188CUS on the internal USB host port, `0bda:8176` |
| RTC | HYM8563, I2C0 address 0x51 (no 6.1 setup yet) |
| Accelerometer | MMA7660, I2C1 address 0x4c |
| Sound | codec inside the RK2928, speaker amplifier on a GPIO |
| Console | UART2, 115200 8N1 |

## Do not include rk3xxx.dtsi

The RK2928 looks like an RK3066 with one core, but many addresses and interrupts differ. One difference is dangerous: 0x20004000 is the PMU on the RK3066 and the **DDR controller** on the RK2928.

| Node | rk3xxx.dtsi | RK2928 |
|---|---|---|
| UART2 | 0x20064000, SPI 36 | 0x20068000, SPI 22 |
| SDMMC0 | SPI 23 | SPI 14 |
| USB OTG, host | SPI 16, 17 | SPI 10, 11 |
| NANDC | SPI 27 | SPI 18 |
| SARADC | SPI 26 | SPI 17 |
| DMAC2 | SPI 2, 3 | SPI 0, 1 |
| 0x20004000 | PMU | DDR controller |

The GIC, L2 and SDMMC addresses are the same on both.

## Main blocks

Interrupts are given as GIC number and as the SPI number for the device tree (GIC number minus 32).

| Block | Address | Interrupt | Clocks and resets | Source |
|---|---|---|---|---|
| GIC distributor, CPU interface | 0x1013d000, 0x1013c100 | | | S, B |
| PL310 | 0x10138000 | | off when the loader jumps to the kernel | S, F |
| CRU | 0x20000000 | | PLL 0x00, MODE 0x40, CLKSEL 0x44, CLKGATE 0xd0, SOFTRST 0x110, MISC 0x134 | S, B |
| GRF | 0x20008000 | | iomux from +0xa8 | S, B |
| timer0 | 0x20044000 | 60, SPI 28 | CLKSEL2 bit 4: 0 = 24 MHz, 1 = peri_pclk | S, B |
| timer1 | 0x20046000 | 61, SPI 29 | CLKSEL2 bit 5 | S, B |
| UART2 | 0x20068000 | 54, SPI 22 | CLKSEL15 bits 9:8 = 2 for 24 MHz | F, B |
| GPIO0 to GPIO3 | 0x2007c000, 0x20080000, 0x20084000, 0x20088000 | 68 to 71, SPI 36 to 39 | CLKGATE8 bits 9 to 12 | S |
| SDMMC0 | 0x10214000 | 46, SPI 14 | CLKSEL11, CLKGATE2 bit 11, hclk CLKGATE5 bit 10 | S, B |
| USB OTG | 0x10180000 | 42, SPI 10 | PHY in the GRF | S, B |
| USB host | 0x101c0000 | 43, SPI 11 | PHY in the GRF | S, B |
| LCDC | 0x1010e000 | 41, SPI 9 | dclk 74.25 MHz from GPLL / 4 | F, B |
| Camera interface | 0x1010a000 | 40, SPI 8 | MCLK 24 MHz | F, B |
| NANDC | 0x10500000 | 50, SPI 18 | | S, B |
| I2C0, I2C1, I2C2 | 0x20072000, 0x20056000, 0x2005a000 | 56, 57, 58 | GRF 0x144 bits 11+n select the newer controller | F, B |
| I2S | 0x10220000 | 51, SPI 19 | DMA requests 0 and 1 | F, B |
| Audio codec | 0x20030000 | | its clock gate is in CLKGATE5 | F, B |
| PWM0 to PWM3 | 0x20050000, step 0x10 | | one gate for all: CLKGATE7 bit 10 | S, B |
| SARADC | 0x2006c000 | 49, SPI 17 | | S, B |

Clock rates under 3.0, which 6.1 keeps: APLL 816 MHz, DPLL 792, CPLL 798, GPLL 297.

## Pins used on the R104

| Pin | Use |
|---|---|
| GPIO0_D1 | power key, active low |
| GPIO0_D2 | PWM0, backlight |
| GPIO0_D4 | PWM2, **sets the voltage of the core logic**: must keep running |
| GPIO1_A1 | power hold: must be high or the board switches off. Also an I2S pad: never give it to I2S |
| GPIO1_B4 | charger detect, active low |
| GPIO3_C3 | touch reset, active low |
| GPIO3_C5 | backlight enable, active high |
| GPIO3_C7 | touch interrupt, falling edge |
| GPIO3_D2 | panel enable, active low |
| GPIO3_D1 | accelerometer interrupt, not used |
| GPIO3_D3 | Wi-Fi power, active low |
| GPIO3_D4 | speaker amplifier, active high |
| GPIO3_D7 | camera power-down |
| GPIO2_C4, GPIO2_C5 | I2C2 SDA and SCL, function 3 |
| SARADC channel 0, 1 | battery voltage, volume and back keys |

**UART2 pads are not clear.** The loader sets GPIO2_C0/C1 (function 3), while the SDK describes UART2 on GPIO2_C6/C7. The factory kernel can also route it to the D+/D- lines of the OTG port (GRF 0x20008190). The 6.1 port leaves the pads as the loader set them.

## Memory map at boot

| Range | Use |
|---|---|
| 0x60000800 | ATAGs from the loader |
| 0x60004000 | 6.1 page table |
| 0x60008000 and up | 6.1 kernel after decompression |
| 0x60408000 | where loader 1.24 puts the kernel and jumps to |
| 0x62000000 | ramdisk address of loader 1.24 |

6.1 is built without HIGHMEM, so it uses 768 MiB of the 1 GiB.
