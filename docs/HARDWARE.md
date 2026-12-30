# SINO WEALTH Wired Gaming Mouse (3402:0200): hardware map

Derived from a local 32 KiB factory flash dump
(SHA-256 `37f35df67c034450d1660704cd61e38cb1101d49008072a6c969144dfd294038`, 28 KiB firmware slice
SHA-256 `055add2f15228c3f3bbe34a0d414832934e3ce0067aeed6232b1342254699639`, 4 KiB bootloader slice
SHA-256 `6f95a04a21d2a5265d07a47c6e4e2bffd688f538281a9d841f4260c8c2e44f7c`), read
with sinowisp 2.1.0 (`--platform sh68f881 --isp_iface_num 1 --isp_report_id 5 --section full`).
This file is the hardware reference for a clean-room GPL firmware; no factory code is copied.

## MCU and flash layout
- Sinowealth 1T 8051 @ 24 MHz, same SFR map as the SH68F903A (`firmware/sh68f90x.h`:
  USB SIE `0x91-0x9D`, IB flash/SSP `0xF2-0xFC`, `P5=0x88` `P6=0xC0` `P7=0xF8`, `PLLCON`/`CLKCON`).
  Note that GPIO `P3` occupies SFR `0xA0` (standard 8051 `P2`), so SDCC's default `MOVX @Ri`
  startup must be bypassed (`__sdcc_external_startup` returns `1`).
- 32 KiB flash (512-byte erase sectors; erased bytes read `0x00`, byte program `0x6E` sets `0 -> 1`):
  - `0x0000-0x6FFF`: 28 KiB firmware window (factory uses `0x0000-0x5BFF`; Mouse GPL uses
    `0x0000-0x5FFF` for code, `0x6000-0x61FF` macros, `0x6200-0x65FF` config journal, `0x6600`
    first-boot verified marker, `0x6FFB-0x6FFD` bootloader jump vector).
  - `0x7000-0x7FFF`: 4 KiB ISP bootloader (MD5 `8523726ab36a2764c948288715125a9f`, tag `"SHXSD2962"` at `0x7C00`).
- Factory firmware entry `0x375F` (via the `LJMP` at `0x6FFB` that the bootloader jumps to).
- Firmware-to-ISP jump: `CLR EA; MOV B,#0A5h; MOV A,#5Ah; LJMP 7B00h`.
- Bootloader manual entry is a `P0.0`/`P0.1` handshake (internal PCB programmer pads), **not a button**.
  Custom firmware must check a held mouse button in Flash Page 0 (`< 0x0800`) at boot and jump to
  `0x7B00` so an interrupted flash can always be recovered without opening the shell.

## ISP bootloader (`SHXSD2962`) protocol quirks
- **Cold-boot valid flag (`0x7017`):** after reset (`0x0000: LJMP 0x7000`, watchdog kick at `0x7006`,
  and `P0.0`/`P0.1` pad check at `0x7425`), the bootloader reads flash `0x6FFB`. If `flash[0x6FFB] == 0x02`
  (`LJMP`), it jumps to `0x6FFB`; otherwise it stays in USB ISP mode (`0603:1020`).
- **Erase (`0x45` on report 5, `0x7382`):** erases sectors `0x37..0x00` (`0x0000..0x6FFF` -> `0x00`),
  programs `02 70 00` (`LJMP 0x7000`) at `0x0000..0x0002`, leaves `0x6FFB..0x6FFD` at `0x00`, and sets
  IRAM `21h = 1` (unlocks flash readback).
- **Enable (`0x55` on report 5, `0x73AD`):** sets IRAM `21h = 1` **and immediately programs `0x02` to
  flash `0x6FFB`**. If `0x55` is sent to read an erased or incomplete chip, `0x45` (Erase) **must** be
  issued before leaving ISP; rebooting (`0x5A`) without valid firmware leaves `0x6FFB` armed (`02 00 00`
  -> `LJMP 0x0000` -> `0x7000` watchdog-kicking infinite loop).
- **Write (`0x57` on report 5 + 2049-byte `0x77` pages on report 6, `0x72D9`):** when writing page 0
  (`write_ptr == 0x0000`), the bootloader relocates bytes `1..2` (reset target) to `0x6FFC..0x6FFD`
  and writes bytes `3..2047` to `0x0003..0x07FF`.
- **Read (`0x52` on report 5 + 2049-byte `0x72` pages on report 6, `0x7117`):** requires `21h == 1`.
  Always synthesizes byte `0x0000` as `0x02` and bytes `1..2` from `0x6FFC..0x6FFD` (so an erased chip
  reads back as `02 00 00 00 ...`, never all zeros), and masks `0x6FFB..0x6FFD` to `00 00 00`.

## USB (factory)
- Interface 0: boot mouse, 5 buttons, X/Y 16-bit, wheel 8-bit, AC Pan 8-bit.
- Interface 1: keyboard (report 1), consumer (report 2), vendor input (report 7, 7 B),
  vendor feature reports 4 (519 B config blob), 5 (5 B command; `0x75` = enter ISP), 8 (32 B).

## Optical sensor: PixArt PAW3212DB/PAW3220-class
- 3-wire serial: `NCS = P6.0`, `SCLK = P7.3`, `SDIO = P7.1` (bidirectional, open-drain style via `P6CR`/`P7CR`).
- Write: `NCS` low, `addr | 0x80`, data (MSB first, data set while `SCLK` low), `NCS` high.
- Read: `NCS` low, `addr`, wait `t_SRAD`, 8 bits sampled after `SCLK` rises, `NCS` high.
- Registers used: `0x00` Product_ID (expects `0x30`); `0x02` Motion; `0x03` dX lo; `0x04` dY lo;
  `0x12` dXY hi nibbles; `0x06` Config (`=0x11`); `0x09` write-protect (`0x5A` unlock / `0x00` lock);
  `0x0D` / `0x0E` CPI X/Y; `0x19` (`=0x0C`).
- Factory routines: write `0x3AE5` (`R7=addr, R5=data`); read `0x3E17` (`R7=addr`, returns `R7`).

## Buttons: 8 inputs, active low, pull-ups (scan at `0x1D1A`, `INSCON |= 0x40` while reading)
| bit | pin  | function | bit | pin  | function |
|-----|------|----------|-----|------|----------|
| 0   | P0.5 | Left     | 4   | P7.0 | Forward  |
| 1   | P0.7 | Right    | 5   | P6.1 | DPI      |
| 2   | P4.2 | Middle   | 6   | P7.6 | LED mode |
| 3   | P4.3 | Back     | 7   | P7.7 | Profile  |

## Wheel
- Quadrature encoder on `P5.3` / `P5.4` (pull-ups enabled via `P5PCR |= 0x18`), detents at `00` and `11`
  (decoded at `0x4789`).

## LEDs
7 RGB LEDs, multiplexed 3 colour rows × 7 PWM columns:

- Colour rows: `P6.3` (red) / `P6.4` (green) / `P6.5` (blue), active low (`ORL P6,#38h` = all rows off).
- Columns (hardware PWM, brightness = `DUTY2L`): LED `0..3` = `PWM10..13` on `P2.0..P2.3` (`DUTY2L(6..9)`),
  LED `4..6` = `PWM00..02` on `P3.0..P3.2` (`DUTY2L(0..2)`).
- PWM registers are XRAM-mapped: `PWMxyCON` at `0xFF80..` (group 0 `FF80-85`, group 1 `FF86-8B`);
  bit 7 = group run (channel 0 register), bit 3 = pin output enable, bits 0-2 = clock divider.
  Period `PERDL 0xFF98+g` / `PERDH 0xFF9C+g` (`0x00FF`, ~23.5 kHz, `DUTY1=0`). Per channel `n`:
  `DUTY1L FFA0+n`, `DUTY1H FFB8+n`, `DUTY2L FFD0+n`, `DUTY2H FFE8+n`.
- Row scan timer = `PWM4` (SFR `0xDA PWM40CON=0xC3`, `0xDD/0xDE` period `0x0384`, ~300 µs per row),
  interrupt vector `0x0063` (`__interrupt(12)`), enable `IEN1` bit 5, flag `PWM40CON` bit 5.

## USB controller notes
- **EP0 `OW`/`OVER` latch:** `USBIF1` bit 5 (`OW`) / bit 6 (`OVER`) latch when a `SETUP` arrives before
  the previous transfer's events were served. While set, writes to `EP0CON.OEPRDY` are ignored, so the
  status stage of the new request is NAKed until host timeout. Clear `SETUP` first, then `OW | OVER` as a
  separate write, and clear `OW | OVER` before every `EP0CON |= OEPRDY`.
- **Suspend / Resume / Remote Wakeup:** `USBIF1_SUSP` (bit 1) re-asserts every ~3 ms while the bus is idle.
  Keep `USBIE1 = 0x57` (`SOF` masked) during active use to avoid 1,000 IRQs/s; on `SUSP` while configured,
  switch `USBIE1` to `0x5D` (`SUSP` masked, `SOF` unmasked) so zero USB IRQs fire during sleep and the first
  `SOF`/`RESM`/`SETUP`/`USBRST` wakes the device. Remote wakeup K-state pulse: `USBCON &= ~0x01; USBCON |= 0x02`.

## Factory port init (`0x4427`)
`P0CR=5C P1CR=3F P2CR=3F P3CR=38 P4CR=EB P5CR=87 P6CR=F9 P7CR=E9`
`P0PCR=FC P1PCR=3F P2PCR=30 P3PCR=3F P4PCR=7F P5PCR=7F P6PCR=FE P7PCR=E1`
`P0=00 P1=00 P2=20 P3=07 P4=80 P5=00 P6=3E P7=E0`
