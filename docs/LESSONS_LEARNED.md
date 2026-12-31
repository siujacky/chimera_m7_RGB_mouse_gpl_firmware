# Lessons Learned: Mouse GPL Firmware (SH68F90x / USB 3402:0200)

Engineering post-mortem of hardware quirks, bootloader hazards, 8051/SDCC optimizations, and
testing traps uncovered while developing, auditing, and hardening the clean-room GPLv3 firmware and
WebHID flasher for the iBUYPOWER Chimera M7 RGB mouse.

---

## 1. Sino Wealth `SHXSD2962` ISP Bootloader Traps (`0x7000–0x7FFF`)

### 1.1 `0x55` (Enable) writes `0x02` to flash `0x6FFB` immediately
- **Symptom:** Opening an erased or interrupted chip in ISP mode (`0603:1020`), reading flash, and
  exiting via `0x5A` (Reboot) without flashing valid firmware can lock the MCU in a boot loop.
- **Root cause:** Disassembly of bootloader handler `0x73AD` showed that feature report 5 command
  `0x55` does more than set IRAM `21h = 1` (unlocking `0x52` flash reads) — it **immediately
  programs `0x02` (`LJMP` opcode) to flash `0x6FFB`**. At cold boot (`0x7017`), the bootloader checks
  `flash[0x6FFB] == 0x02`; if armed on an erased chip (`0x6FFC..0x6FFD == 0x0000`), it executes
  `LJMP 0x0000` -> `LJMP 0x7000`, kicks the hardware watchdog at `0x7006`, and loops forever
  without enumerating USB.
- **Fix:** Whenever a flasher sends `0x55` to inspect a chip and subsequently cancels or aborts on
  non-bootable flash, it **must** send `0x45` (Erase) instead of `0x5A` (Reboot) before closing the
  device (`ispSafeLeave()` in [`web/mouse_gpl_studio.html`](../web/mouse_gpl_studio.html)). `0x45`
  clears `0x6FFB` back to `0x00` so the MCU stays safely in USB ISP mode on the next plug-in.

### 1.2 `0x52` (Read) always synthesizes `0x02` at byte `0x0000`
- **Symptom:** Checking `buf.every(b => b === 0)` failed to detect an erased chip, causing the
  browser flasher to treat empty flash as unknown stock firmware and download a useless 28 KiB
  backup file.
- **Root cause:** Bootloader read handler `0x7117` never returns raw flash at `0x0000..0x0002`
  (which always holds `02 70 00`, `LJMP 0x7000`). Instead, it synthesizes byte `0` as literal
  `0x02` and bytes `1..2` from `0x6FFC..0x6FFD`, while masking `0x6FFB..0x6FFD` to `00 00 00`. An
  erased chip therefore reads back as `02 00 00 00 ...`, never all zeros.
- **Fix:** Check `app.subarray(1).every(b => b === 0)` to identify erased flash, skip downloading an
  empty backup, and verify `(app[1] << 8) | app[2]` points to a non-empty reset handler before
  marking an image bootable.

### 1.3 Held-button ISP recovery must live in Flash Page 0 (`< 0x0400`)
- **Why:** Hardware bootloader entry (`0x7425`) checks internal PCB pads `P0.0`/`P0.1`, **not** a
  mouse button. If a 2,048-byte ISP write fails mid-flash after page 0, the bootloader's jump at
  `0x6FFB` still targets `__sdcc_gsinit_startup` (located in Page 0).
- **Fix:** `clock_and_ldo_init()`, `gpio_init()`, `input_read_buttons_raw()`, `isp_jump()`, and
  `early_boot_init()` are placed at the top of [`firmware/main.c`](../firmware/main.c) and called
  from `__sdcc_external_startup()` before `main()`. [`tools/sim_verify.py`](../tools/sim_verify.py)
  asserts every recovery symbol links below `0x0400` (well inside the first 2 KiB ISP write page
  `0x0000..0x07FF`), ensuring plug-in-while-holding-a-button recovers even a half-written chip.

### 1.4 Mock the real silicon, not an idealized spec
- **Lesson:** Early WebHID tests modeled ISP `0x55` as a pure read-enable boolean and `0x52` as a
  flat `flash.slice()`, allowing both `0x6FFB` and `0x02`-prefix bugs to pass CI undetected.
  [`web/test/mock_hid.js`](../web/test/mock_hid.js) now implements the exact `0x6FFB..0x6FFD`
  relocation, `0x02` synthesis, and `0x45` sector erase semantics, backed by Scenario D (erased-chip
  recovery test).

---

## 2. SH68F90x MCU & USB SIE Quirks

### 2.1 `P3` occupies SFR `0xA0` — never allow SDCC `MOVX @Ri` or non-empty `XINIT`
- **Root cause:** On standard 8051 cores, `0xA0` is `P2` (the upper address latch for `MOVX @R0` /
  `MOVX @R1`). On SH68F90x, `0xA0` is GPIO `P3` (`P3.0..P3.2` drive RGB LED PWM columns 4–6) and
  paged XRAM uses `XPAGE` (`0xF7`). SDCC's default C runtime startup uses `MOVX @Ri` loops to zero
  `XSEG` and copy `XINIT`.
- **Fix:** `__sdcc_external_startup()` returns `1` to bypass SDCC's `XSEG`/`XINIT` initialization,
  runtime code explicitly zeroes XRAM buffers where needed, and `sim_verify.py` asserts
  `l_XINIT == 0` so no `__xdata` global with a static initializer can silently break startup.

### 2.2 Two-step `USBIF1` clear for EP0 `OW` / `OVER` latches
- **Symptom:** Rapid back-to-back control requests (`SETUP` arriving while a previous status stage
  is still pending) caused EP0 control transfers to hang until the host timed out.
- **Root cause:** When `USBIF1_OW` (bit 5) or `USBIF1_OVER` (bit 6) latches, the SIE ignores writes
  to `EP0CON_OEPRDY`. Clearing `SETUP | OW | OVER` in a single write does not reliably release the
  latch.
- **Fix:** Clear `USBIF1_SETUP` first, clear `USBIF1_OW | USBIF1_OVER` in a separate statement, and
  clear `USBIF1_OW | USBIF1_OVER` again immediately before every `EP0CON |= EP0CON_OEPRDY`.

### 2.3 Dynamic `USBIE1` masking stops 1 kHz `SOF` overhead and 3 ms `SUSP` storms
- **Root cause:** Leaving `USBIF1_SOF` unmasked fires 1,000 interrupts/second continuously during
  normal mouse movement. Conversely, leaving `USBIF1_SUSP` unmasked during USB bus suspend re-fires
  the USB ISR every ~3 ms while the PC is asleep.
- **Fix:** [`firmware/usb.c`](../firmware/usb.c) switches between two interrupt masks:
  - `USBIE1_ACTIVE = 0x57` (`SOF` masked, `SUSP` enabled) during active operation: zero background
    `SOF` interrupts.
  - `USBIE1_SUSP = 0x5D` (`SUSP` masked, `SOF` unmasked) upon entering USB suspend: zero interrupts
    during host sleep, waking immediately on the first `SOF`, `RESM`, `SETUP`, or `USBRST`, or
    pulsing `USBCON_WKUP` (`DEVICE_REMOTE_WAKEUP`) when the user clicks a button or scrolls the wheel.

### 2.4 Sino Wealth SSP flash erases to `0x00` (not `0xFF`)
- **Detail:** Sector erase (`0xE6`) clears all 512 bytes to `0x00`, and byte program (`0x6E`) sets
  bits `0 -> 1`. Wear-levelled config journal discovery (`0x6200..0x65FF`), macro validation
  (`0x6000..0x61FF`), and the first-boot verification marker (`0x6600`) must treat `0x00` as erased.
  All SSP unlock sequences (`IB_CON1..5`) run with `EA = 0` and `XPAGE = 0`, followed by `NOP`s and
  explicit `IB_CON` clearing so stray execution can never trigger a flash write.

### 2.5 Simulator Timer2 vector mismatch (`0x0003` vs. `0x002B`)
- **Detail:** SH68F90x routes Timer2 to interrupt vector `0x0003` (`IEN0.0`), whereas `ucsim_51`
  simulates a standard 8052 with Timer2 at `0x002B` (`IE.5`). `tools/make_image.py` mirrors the
  `0x0003` vector jump into `0x002B` **only** in `build/mouse_gpl_sim_32k.hex`, keeping the real
  ISP binary (`mouse_gpl_isp.bin`) clean.

---

## 3. 8051 / SDCC Footprint & Latency Optimizations

Auditing and tightening the firmware reduced Flash usage by **925 bytes** (`12,749 B -> 11,824 B`,
`< 49%` of the 24 KiB code window) and XRAM by **81 bytes** (`938 B -> 857 B`) while leaving
**135 bytes** of hardware stack (`0x79..0xFF`) and a measured worst-case 1 ms main-loop tick of
**477 µs** on physical hardware at 1,000 Hz polling with RGB spectrum active.

1. **3.3 kHz LED row-scan ISR (`led_isr`) shrunk from 305 B to 135 B (>60% faster):**
   - Moved the 21-byte framebuffer `g_led_fb[3][7]` from `__xdata` to `__idata` (`0x64..0x78`) so
     the ISR reads duty bytes via `@R0` instead of `DPTR`/`MOVX`.
   - Replaced runtime `row * 7` (`MUL AB`) and `(1 << row)` (`DJNZ` shift loop) with 3-byte lookup
     tables (`s_row_base`, `s_row_p6`).
   - Replaced 14 `MOVX` read-modify-writes (`|= 0x08` / `&= ~0x08`) on `PWMxxCON` registers with
     direct constant writes (`0x89`/`0x81` on group-0/1 channel 0 to preserve bit 7 `PWM_RUN`,
     `0x09`/`0x01` on channels 1–3).
2. **8-bit EP0 `wLength` clamping (`s_wlen`):**
   - Because every USB/HID descriptor on this mouse is `< 255` bytes, clamping
     `s_wlen = (wLength >= 256) ? 0xFF : lo` once when reading `SETUP` eliminated 16-bit `uint16_t`
     arguments across 18 `ep0_start_in_*()` call sites in `usb.c`.
3. **Eliminating SDCC math library helpers (`_mulint`, `DIV AB`):**
   - Replaced `ms * 2000u` in `app_timestamp()` with `(ms << 11) - (ms << 5) - (ms << 4)`,
     dropping `_mulint.rel` from the linked binary.
   - Replaced `% NUM_LEDS` (`DIV AB`) in `LED_MODE_COMET` with compare-subtract and precomputed
     scaled RGB bytes outside per-LED loops.
4. **Targeted `__data` / `__bit` placement & disjoint ISR call graphs:**
   - Promoted hot main-loop/ISR scalars (`g_btn_raw`, `g_mouse_btns`, `g_sniper`, `g_sns_*`,
     `g_cfg_dirty`, EP0 state flags) from `__xdata` to `__data` and `__bit` (`0x20..0x23`).
   - Kept `vendor_poll()` strictly in the main loop so `main`, `usb_isr`, `timer2_isr`, and
     `led_isr` share zero helper functions, allowing SDCC static local overlaying (`Q` segment) with
     no `reentrant` stack penalty.

---

## 4. Protocol, Input & Testing Edge Cases

- **12-bit sensor accumulator overflow (`±30000` clamp):** Adding 12-bit signed PAW3212 deltas
  (`-2048..+2047`) into `int16_t` accumulators before clamping to `±32767` could wrap `int16_t`
  during fast swipes at 125 Hz polling or brief USB NAKs. Clamping `s_acc_x`/`s_acc_y` to `±30000`
  guarantees `2,767` counts of headroom on every sample.
- **Macro media taps (`MSTEP_CONSUMER`) and low-polling-rate clicks:**
  - *0 ms last-step cutoff:* Natural macro completion used to call `macro_stop()`, clearing
    `s_m_consumer_hold` and aborting a trailing `delay=0` media tap before EP2 transmitted it.
    Natural completion now lets `s_m_consumer_hold` drain for its full 20 ms tap.
  - *Back-to-back identical media taps:* Two consecutive `MSTEP_CONSUMER` steps with `delay=0` now
    force one `0x0000` release report between presses so the host OS registers both taps.
  - *Sub-interval clicks at 125–500 Hz:* `s_m_btn_unsent` latches macro mouse-button presses until
    the next scheduled EP1 poll frame so `delay < POLL_DIV` clicks are never dropped.
- **8-bit macro media code vs. 16-bit button consumer action:** 3-byte macro steps (`op, code,
  delay`) store an 8-bit Consumer Page usage (`0x00..0xFF`), whereas 3-byte button bindings
  (`ACT_CONSUMER, lo, hi`) store a full 16-bit usage (needed for `> 0xFF` usages like `0x0192`
  Calculator). `host/mouse_gpl_ctl.py` now rejects `> 0xFF` in `macro set` with a clear error
  pointing to button `media:` bindings instead of silently truncating `& 0xFF`.
- **`VCMD_DEFAULTS` macro preservation:** Firmware, WebHID Studio, and CLI now agree on
  `VCMD_DEFAULTS [save, clear_macros]`: resetting settings preserves user macros unless
  `clear_macros` (`--macros`) is explicitly requested.
- **True 1 ms tick load & atomic `g_ms`:** `measure_tick_load()` now computes
  `app_timestamp() - tick_t0` across Timer2 reloads (fixing a modulo-1 ms wrap that masked overruns
  in 12T `uCsim`), and `VCMD_LIVE` snapshots 16-bit `g_ms` under `EA = 0` to prevent torn reads.
- **Headless Chrome timer throttling in WebHID CI:** Chromium `--headless=new` throttles
  `setTimeout(..., 1)` to 1,000 ms on backgrounded pages, stalling multi-packet feature-report
  handshakes. Passing `--disable-background-timer-throttling`,
  `--disable-renderer-backgrounding`, and `--disable-backgrounding-occluded-windows` in
  [`web/test/run_studio_test.mjs`](../web/test/run_studio_test.mjs) keeps the full 4-scenario
  browser test suite deterministic (~2–3 s).

---

## 5. UX, Multi-Button Chords & Desktop Compositor Lessons (`v1.5`–`v1.8`)

- **Staggered multi-button chords & release-order suppression (`s_btn_suppressed`):** Humans never
  press or release 2–3 buttons (`DPI + Forward/Back` or `Forward + Back + DPI`) within the same
  1 ms scan. Masking chorded side buttons via `s_btn_suppressed` until each side button physically
  releases prevents leaked browser Back/Forward clicks when `DPI` is lifted first, and deferring
  single-side-button DPI steps until side-button (or DPI) release allows a staggered 3-button
  `Forward + Back + DPI` press to toggle Keep-awake without bumping DPI mid-chord.
- **Accidental top-button protection (`dpi:shift`) & `all-off` LED cycling:** Because the top DPI
  button sits right behind the scroll wheel, defaulting it to `DPI_OP_SHIFT` (`Hold + Forward/Back`
  steps across all 8 ascending stages `266..2394 CPI`; solo click does nothing) eliminates
  accidental pointer-speed jumps. Likewise, defaulting lighting to `LED_MODE_OFF` (`all-off`) and
  including `LED_MODE_OFF` in the LED button's short-press cycle (while keeping per-LED HID
  notification overrides active on top) works cleanly for non-gaming desktop setups.
- **Why `1 px` Keep-awake nudges fail under Wayland / HiDPI (`libinput` deceleration):** On Linux
  Wayland compositors with `libinput` adaptive pointer acceleration and `1.5×`–`2×` display scaling,
  an isolated `1`-count raw HID report decelerates to `~0.3` logical pixels (`0` integer `clientX`
  delta in XWayland/Chromium/Electron apps) and is invisible on screen. Using a **`10 px` nudge held
  for `120 ms` before returning `-10 px` (net zero)** every **`120 s` (2 min)** — paired with an
  immediate `640 ms` `±80 px` net-zero wiggle demo on activation — ensures unmistakable visual
  feedback and reliable idle reset across Wayland, X11, and web apps.
