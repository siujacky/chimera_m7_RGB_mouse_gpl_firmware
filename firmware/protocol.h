/* SPDX-License-Identifier: GPL-3.0-or-later */
/*
 * Host <-> firmware protocol for the Mouse GPL firmware (SINO WEALTH 3402:0200).
 * Shared by the 8051 firmware (SDCC) and the host CLI (gcc / python mirror).
 *
 * Copyright (C) 2026 Mouse GPL Contributors
 */
#ifndef MOUSE_PROTOCOL_H
#define MOUSE_PROTOCOL_H

#define MOUSE_VID 0x3402u
#define MOUSE_PID 0x0200u

#define FW_VER_MAJOR 1u
#define FW_VER_MINOR 9u

/* Interface 1 report IDs */
#define REPORT_ID_KEYBOARD 0x01u /* in:  mods, reserved, 6 keys        (9 B incl. ID) */
#define REPORT_ID_CONSUMER 0x02u /* in:  16-bit consumer usage        (3 B incl. ID) */
#define REPORT_ID_ISP      0x05u /* feature: 5 B, [0x75] = enter ISP   (6 B incl. ID) */
#define REPORT_ID_VENDOR   0x08u /* feature: 32 B vendor protocol     (33 B incl. ID) */

#define REPORT_ISP_TOTAL_LEN    6u
#define REPORT_VENDOR_TOTAL_LEN 33u
#define ISP_CMD_ENTER_BOOTLOADER 0x75u

/*
 * Vendor protocol (report 8). Request/response:
 *   host SET_REPORT  [08, cmd, args...]           -> firmware queues it for the main loop
 *   host GET_REPORT  -> [08, cmd, status, data...] status: 0 = OK, 1 = busy (retry), 2 = error
 * Sensor access and flash writes never run inside the USB interrupt.
 */
#define VCMD_GET_INFO      0x01u /* -> sig 'M','G', ver maj, min, product_id, flags, raw_btn, dpi_idx, cpi_reg, poll_div, save_gen */
#define VCMD_GET_CONFIG    0x02u /* [off]            -> off, n, cfg bytes[n<=24]                    */
#define VCMD_SET_CONFIG    0x03u /* [off, n, data]   -> applies (clamped) to live config            */
#define VCMD_SAVE          0x04u /* save config + macros to flash                                   */
#define VCMD_DEFAULTS      0x05u /* [save, clear_macros] restore defaults (and save if save != 0)   */
#define VCMD_RELOAD        0x06u /* reload config + macros from flash                               */
#define VCMD_MACRO_READ    0x07u /* [slot, off]      -> slot, off, n, bytes[n<=24]                  */
#define VCMD_MACRO_WRITE   0x08u /* [slot, off, n, data<=24]                                        */
#define VCMD_SENSOR_READ   0x09u /* [reg, n<=24]     -> reg, n, values (reads reg, reg+1, ...)      */
#define VCMD_SENSOR_WRITE  0x0Au /* [reg, val]       (write-protect is handled by the firmware)    */
#define VCMD_SENSOR_BURST  0x0Bu /* [wreg, wval, rreg, n<=24, flags] write wreg=wval (if flags&1), then
                                    read rreg n times: generic pixel/frame-grab helper              */
#define VCMD_LIVE          0x0Cu /* -> raw_btn, motion, dx lo/hi, dy lo/hi, wheel, idle_s lo/hi,
                                    stable_btn, worst tick load lo/hi (0.5 us), ms counter lo/hi    */
#define VCMD_PLAY_MACRO    0x0Du /* [slot]                                                          */
#define VCMD_LED_TEST      0x0Fu /* [pattern] 0 = back to effects; 1..3 = all LEDs row 0/1/2 only;
                                    0x10+n = LED n white; 0x20 = all rows all LEDs full */
#define VCMD_LED_OVERRIDE 0x10u /* [mask, r, g, b, style] -> active mask. Gives the LEDs in mask (bit 0 = LED 1
                                   .. bit 6 = LED 7) their own colour on top of the running effect, e.g. as
                                   notification lights. style: LED_OV_*. mask 0 only reads the active mask.
                                   Not saved: overrides are gone after unplugging. */
#define VCMD_LED_DIRECT   0x11u /* [mask, R0,G0,B0 .. R6,G6,B6] -> active mask. Atomic 1-packet 7-LED RGB frame
                                   for OpenRGB Direct streaming (RAM only). mask=0 clears all 7 overrides. */
#define LED_OV_CLEAR   0u /* back to the effect */
#define LED_OV_STEADY  1u
#define LED_OV_BLINK   2u
#define LED_OV_BREATHE 3u
#define VCMD_SENSOR_TIMING 0x0Eu /* [set, srad] -> srad. set=1: t_SRAD = srad delay units (1..255),
                                    also stored in config byte CFGO_SNS_SRAD (0 = default)          */

#define VSTATUS_OK    0u
#define VSTATUS_BUSY  1u
#define VSTATUS_ERROR 2u

/* GET_INFO flags */
#define INFO_FLAG_SENSOR_OK 0x01u
#define INFO_FLAG_DIRTY     0x02u
#define INFO_FLAG_KA_ON     0x04u
#define INFO_FLAG_SNIPER    0x08u

/* ---- Configuration (64-byte record, little endian) ---- */
#define NUM_BUTTONS   8u
#define NUM_DPI       8u
#define CPI_REG_MIN   0x01u
#define CPI_REG_MAX   0x3Fu /* PAW3212: CPI ~= reg * 38 */

/* Button action types: action = { type, p1, p2 } */
#define ACT_NONE      0u
#define ACT_MOUSE     1u /* p1 = HID button mask (1 L, 2 R, 4 M, 8 Back, 16 Fwd)               */
#define ACT_KEY       2u /* p1 = modifier mask, p2 = HID keyboard usage                        */
#define ACT_CONSUMER  3u /* p1 | p2 << 8 = consumer usage (e.g. 0x00E9 volume up)              */
#define ACT_DPI       4u /* p1 = DPI_OP_*, p2 = stage for DPI_OP_SET                           */
#define ACT_MACRO     5u /* p1 = slot, p2 = MACRO_MODE_*                                       */
#define ACT_KEEPAWAKE 6u /* toggle keep-awake                                                  */
#define ACT_POLL      7u /* cycle polling rate 1000 -> 500 -> 250 -> 125                       */
#define ACT_LED       8u /* p1 = LED_OP_*, p2 = mode for LED_OP_SET_MODE                       */

#define LED_OP_MODE     0u /* short press: next effect; hold 1 s: LEDs on/off */
#define LED_OP_TOGGLE   1u /* LEDs on/off */
#define LED_OP_BRIGHT   2u /* brightness 25 -> 50 -> 75 -> 100 % */
#define LED_OP_SPEED    3u /* effect speed 2 -> 4 -> 6 -> 8 -> 10 */
#define LED_OP_SET_MODE 4u

#define LED_MODE_DPI        0u /* static, DPI stage colour        */
#define LED_MODE_BREATHE    1u /* breathing, DPI stage colour     */
#define LED_MODE_SPECTRUM   2u /* all LEDs cycle through colours  */
#define LED_MODE_WAVE       3u /* rainbow wave across the LEDs    */
#define LED_MODE_CUSTOM     4u /* static custom colour            */
#define LED_MODE_CUSTOM_BR  5u /* breathing custom colour         */
#define LED_MODE_REACTIVE   6u /* custom colour on click, fades   */
#define LED_MODE_COMET      7u /* DPI colour running around       */
#define LED_MODE_SPEC_BR    8u /* breathing through the spectrum  */
#define LED_MODE_OFF        9u /* all LEDs off (default)             */
#define LED_MODES          10u

#define DPI_OP_CYCLE  0u
#define DPI_OP_UP     1u
#define DPI_OP_DOWN   2u
#define DPI_OP_SNIPER 3u /* hold: use sniper_cpi                                               */
#define DPI_OP_SET    4u
#define DPI_OP_SHIFT  5u /* hold + Fwd/Back steps DPI up/down; single click ignored            */

#define MACRO_MODE_ONCE   0u /* play once per press                                             */
#define MACRO_MODE_HOLD   1u /* repeat while held                                               */
#define MACRO_MODE_TOGGLE 2u /* press to start repeating, press again to stop                   */

/* cfg flags */
#define CFG_INVERT_X   0x01u
#define CFG_INVERT_Y   0x02u
#define CFG_SWAP_XY    0x04u
#define CFG_WHEEL_INV  0x08u
#define CFG_LED_OFF    0x10u
#define CFG_KA_ENABLE  0x20u

#define CFG_MAGIC 0x4Du /* 'M' */
#define CFG_VERSION 2u

/* Byte offsets inside the 64-byte config (also the wire format for GET/SET_CONFIG) */
#define CFGO_MAGIC        0u
#define CFGO_VERSION      1u
#define CFGO_DPI_COUNT    2u  /* 1..8 */
#define CFGO_DPI_IDX      3u
#define CFGO_DPI          4u  /* 8 x CPI register value */
#define CFGO_DPI_COLOR    12u /* 8 x LED color bits: 1 R, 2 G, 4 B */
#define CFGO_SNIPER       20u /* CPI register value while sniper held */
#define CFGO_POLL_DIV     21u /* 1, 2, 4, 8 -> 1000, 500, 250, 125 Hz */
#define CFGO_DEBOUNCE     22u /* 0..30 ms eager lockout */
#define CFGO_FLAGS        23u
#define CFGO_KA_INTERVAL  24u /* u16 seconds idle before a keep-awake nudge (5..3600) */
#define CFGO_KA_DIST      26u /* 1..50 px */
#define CFGO_LED_BRIGHT   27u /* 0..255 */
#define CFGO_BUTTONS      28u /* 8 x {type, p1, p2} = 24 bytes */
#define CFGO_SNS_SRAD     52u /* sensor t_SRAD override, 0 = firmware default */
#define CFGO_LED_MODE     53u /* LED_MODE_* */
#define CFGO_LED_SPEED    54u /* 1..10 */
#define CFGO_LED_RGB      55u /* custom colour R, G, B */
#define CFGO_RESERVED     58u /* 58..63 */
#define CFG_SIZE          64u

/* ---- Macros: 8 slots x 64 bytes. byte 0 = step count (0..21), then 3-byte steps ---- */
#define MACRO_SLOTS      8u
#define MACRO_SLOT_SIZE  64u
#define MACRO_MAX_STEPS  21u
#define MSTEP_KEY_DOWN   1u /* code = HID keyboard usage (0xE0..0xE7 = modifiers) */
#define MSTEP_KEY_UP     2u
#define MSTEP_BTN_DOWN   3u /* code = mouse button mask */
#define MSTEP_BTN_UP     4u
#define MSTEP_WAIT       5u /* only the delay */
#define MSTEP_CONSUMER   6u /* code = low byte of consumer usage, tapped */
/* step = { op, code, delay_ms (0..255, applied after the step) } */

#endif /* MOUSE_PROTOCOL_H */
