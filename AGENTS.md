# Agent Instructions — Mouse GPL Firmware (`3402:0200`)

Before editing firmware, host tools, or the WebHID flasher, read:
- [`docs/AI_HANDOVER.md`](docs/AI_HANDOVER.md) — architecture, Flash/IRAM/XRAM memory maps, verification & release runbook
- [`docs/LESSONS_LEARNED.md`](docs/LESSONS_LEARNED.md) — `SHXSD2962` bootloader traps, SH68F90x SIE/GPIO quirks, 8051/SDCC optimizations
- [`docs/HARDWARE.md`](docs/HARDWARE.md) & [`docs/HID_PROTOCOL.md`](docs/HID_PROTOCOL.md) — pinout, SFRs, and Feature Report 8 protocol

## Hard Safety Rules (Never Violate)

1. **Clean-room GPLv3:** Never copy, commit, or distribute factory flash dumps (`factory_full_32k.bin`, `factory_firmware_28k.bin`, `bootloader_local.bin`).
2. **Flash boundaries & recovery:** Never touch `0x7000..0x7FFF` (ISP bootloader) or place code `>= 0x6000` (NVM window). Keep `early_boot_init` + `isp_jump` (`MOV B,#0xA5; MOV A,#0x5A; LJMP 0x7B00`) in Flash Page 0 (`< 0x0400`) and keep HID Feature Report 5 (`0x75`) functional.
3. **No `MOVX @Ri` / no `XINIT`:** Keep `__sdcc_external_startup()` returning `1` and `l_XINIT == 0` (never give `__xdata` globals non-zero compile-time initializers; SFR `0xA0` is GPIO `P3`, not `P2`).
4. **Disjoint ISR call graphs:** `main()`, `usb_isr()`, `timer2_isr()`, and `led_isr()` must share zero helper functions. Keep vendor protocol and flash SSP writes in `main()`.
5. **USB SIE quirks:** Clear `USBIF1_SETUP` first, then `USBIF1_OW | USBIF1_OVER` in a separate write (and before `EP0CON |= OEPRDY`); keep `USBIE1` switching between `0x57` (active) and `0x5D` (suspended).
6. **ISP `0x55` / `0x6FFB` hazard:** Bootloader command `0x55` writes `0x02` to `0x6FFB` immediately, and `0x52` prefixes byte `0` with `0x02`. When leaving ISP on an erased or uncommitted chip, always send `0x45` (Erase) instead of `0x5A` (Reboot).

## Verification

Always run the full build, static analysis, `uCsim` 8051 simulation, and headless-Chrome WebHID suite before finishing:

```sh
make clean && make web
```
