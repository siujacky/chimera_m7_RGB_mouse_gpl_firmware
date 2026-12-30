# SINO WEALTH Wired Gaming Mouse (3402:0200): hardware map

Derived from the factory flash dump `factory/factory_full_32k.bin`
(sha256 `37f35df67c034450d1660704cd61e38cb1101d49008072a6c969144dfd294038`), read 2026-12-29
with sinowisp 2.1.0 (`--platform sh68f881 --isp_iface_num 1 --isp_report_id 5 --section full`).
Disassembly: `python3 -I tools/dis51.py factory/factory_full_32k.bin --sh68f90 > analysis/factory.lst`.
This file is the hardware reference for a clean-room GPL firmware; no factory code is copied.

## MCU and flash layout
- Sinowealth 1T 8051, same SFR map as the SH68F903A in `~/Work/chimera_km7/gpl/firmware/sh68f903a.h`
  (USB SIE 0x91-0x9D, IB flash-EEPROM 0xF2-0xFC, P5=0x88 P6=0xC0 P7=0xF8, PLLCON/CLKCON).
- 32 KiB flash: firmware 0x0000-0x6FFF (factory uses 0x0000-0x5BFF), ISP bootloader 0x7000-0x7FFF.
- Bootloader MD5 `8523726ab36a2764c948288715125a9f` (tag "SHXSD2962" at 0x7C00), not the KM7's.
- Factory firmware entry 0x375F (via the LJMP at 0x6FFB that the bootloader jumps to).
- Firmware-to-ISP jump: `CLR EA; MOV B,#0A5h; MOV A,#5Ah; LJMP 7B00h`, the same as the KM7.
- Bootloader manual entry is a P0.0/P0.1 handshake (programmer pads), **not a button**.
  A custom firmware must check a held button at boot and jump to 0x7B00 so it can be recovered.

## USB (factory)
- Interface 0: boot mouse, 5 buttons, X/Y 16-bit, wheel 8-bit, AC Pan 8-bit.
- Interface 1: keyboard (report 1), consumer (report 2), vendor input (report 7, 7 B),
  vendor feature reports 4 (519 B config blob), 5 (5 B command; 0x75 = enter ISP), 8 (32 B).

## Optical sensor: PixArt PAW3212DB/PAW3220-class
- 3-wire serial: NCS = P6.0, SCLK = P7.3, SDIO = P7.1 (bidirectional, open-drain style via P7CR).
- Write: NCS low, `addr|0x80`, data (MSB first, data set while SCLK low), NCS high.
- Read: NCS low, `addr`, wait, 8 bits sampled after SCLK rises, NCS high.
- Registers used: 0x00 Product_ID (expects 0x30); 0x02 Motion; 0x03 dX lo; 0x04 dY lo;
  0x12 dXY hi nibbles; 0x06 Config (=0x11); 0x09 write-protect (0x5A unlock / 0x00 lock);
  0x0D / 0x0E CPI X/Y; 0x19 (=0x0C).
- Factory routines: write 0x3AE5 (R7=addr, R5=data); read 0x3E17 (R7=addr, returns R7).

## Buttons: 8 inputs, active low, pull-ups (scan at 0x1D1A, bitmask at XRAM 0x068E)
| bit | pin  | bit | pin  |
|-----|------|-----|------|
| 0   | P0.5 | 4   | P7.0 |
| 1   | P0.7 | 5   | P6.1 |
| 2   | P4.2 | 6   | P7.6 |
| 3   | P4.3 | 7   | P7.7 |
Bit 6 (P7.6) is the LED mode button and bit 7 (P7.7) the profile button; both are populated.
Physical position of bits 0..5: as listed in the README (L, R, M, Back, Forward, DPI).

## Wheel
- Quadrature encoder on P5.3 / P5.4 (pull-ups enabled via P5PCR |= 0x18), decoded at 0x4789.

## LEDs
7 RGB LEDs, multiplexed 3 colour rows x 7 PWM columns (confirmed electrically only so far:
row order R/G/B and LED order still need a visual check, `mouse_gpl_ctl.py led test ...`).

- Colour rows: P6.3 / P6.4 / P6.5, active low (mask table at code 0x000E = 08 10 20;
  `ORL P6,#38h` = all rows off). Assumed order: red, green, blue.
- Columns (hardware PWM, brightness = DUTY2L): LED 0..3 = PWM10..13 on P2.0..P2.3,
  LED 4..6 = PWM00..02 on P3.0..P3.2.
- PWM registers are XRAM-mapped: PWMxyCON at 0xFF80.. (group 0 FF80-85, group 1 FF86-8B);
  bit 7 = group run (channel 0 register), bit 3 = pin output enable, bits 0-2 = clock divider.
  Period PERDL 0xFF98+g / PERDH 0xFF9C+g. Per channel n: DUTY1L FFA0+n, DUTY1H FFB8+n,
  DUTY2L FFD0+n, DUTY2H FFE8+n.
- Factory setup: PWM00CON=0x02, PWM10CON=0x82, period 0x00FF (~23.5 kHz), DUTY1=0.
- Row scan timer = PWM4 (SFR 0xDA PWM40CON=0xC3, 0xDD/0xDE period 0x0384, ~300 us per row),
  interrupt vector 0x63, enable IEN1 bit 5, flag PWM40CON bit 5. Factory ISR at 0x26B3:
  rows off, column outputs off, load 7 duties for the next row (XRAM 0x0483+4k), outputs on,
  select the row.
- Factory behaviour: input 6 (P7.6) = action `50 07`: short press = next of 10 LED modes
  (config byte 0x2D), hold = LEDs on/off. Input 7 (P7.7) = action `50 06`: switch between
  2 profiles (tables at flash 0x5800/0x5A00 and 0x5900/0x5B00).

## USB controller notes (found the hard way)
- USBIF1 bit 5 OW / bit 6 OVER latch when a SETUP arrives before the previous transfer's
  events were served. While they are set, writes of EP0 OEPRDY are ignored, so the status
  stage of the new request is NAKed until the host times out.
- The factory firmware clears SETUP first, then OW/OVER as a separate write, at the top of
  every USB interrupt, and clears OVER again before each `ORL EP0CON,#01h`. Do the same.

## Factory port init (0x4427)
P0CR=5C P1CR=3F P2CR=3F P3CR=38 P4CR=EB P5CR=87 P6CR=F9 P7CR=E9
P0PCR=FC P1PCR=3F P2PCR=30 P3PCR=3F P4PCR=7F P5PCR=7F P6PCR=FE P7PCR=E1
P0=00 P1=00 P2=20 P3=07 P4=80 P5=00 P6=3E P7=E0
