/* SPDX-License-Identifier: GPL-3.0-or-later */
/*
 * Mouse GPL firmware for the SINO WEALTH Wired Gaming Mouse (USB 3402:0200)
 * MCU: Sino Wealth SH68F90x family (SH68F903A-compatible SFRs), 1T 8051 @ 24 MHz
 * Sensor: PixArt PAW3212-class, 8 buttons, quadrature wheel, RGB DPI LED.
 *
 * Features: DPI stages with colours, sniper (hold) DPI, 125..1000 Hz polling,
 * eager debounce, full button remapping (mouse / keyboard / media / DPI / macro),
 * 8 on-board macros (once / hold-repeat / toggle-repeat), keep-awake nudges,
 * sensor register access + generic burst read for frame-capture experiments.
 *
 * Safety:
 *   - Hold any button while plugging in -> ISP bootloader (before any other init).
 *   - First boot after flashing: if USB is not configured within 10 s -> ISP bootloader.
 *     After the first successful enumeration a marker is written and this stops.
 *
 * Copyright (C) 2026 Mouse GPL Contributors
 */
#include <stdint.h>
#include "sh68f90x.h"
#include "protocol.h"
#include "usb.h"
#include "sensor.h"
#include "config.h"
#include "vendor.h"
#include "app.h"

/* ---------------------------------------------------------------- startup ---- */

/*
 * Clear IRAM (except the two stack bytes holding our return address) and XRAM
 * 0x0000..0x07FF, then return 1 so SDCC skips its own init: its paged MOVX @Ri
 * init assumes P2 at 0xA0 is the XRAM page latch, which is a GPIO port here.
 * (Same approach as the Chimera KM7 GPL startup.)
 */
uint8_t __sdcc_external_startup(void) __naked
{
    __asm
        clr  a
        mov  _RSTSTAT, a
        mov  a, _SP
        dec  a
        dec  a
        jz   00004$
        mov  r0, a
        clr  a
    00001$:
        mov  @r0, a
        djnz r0, 00001$
    00004$:
        mov  a, _SP
        inc  a
        mov  r1, a
        mov  r0, #0xFF
        clr  a
    00005$:
        mov  @r0, a
        dec  r0
        mov  a, r0
        cjne a, ar1, 00006$
        sjmp 00007$
    00006$:
        clr  a
        sjmp 00005$
    00007$:
        mov  dptr, #0x0000
        mov  r6, #0x08
        mov  r7, #0x00
    00002$:
        clr  a
        movx @dptr, a
        inc  dptr
        djnz r7, 00002$
        mov  _RSTSTAT, a
        djnz r6, 00002$
        mov  dpl, #0x01
        ret
    __endasm;
}

/* Jump into the ISP bootloader (it enumerates as 0603:1020/1021) */
void isp_jump(void) __naked
{
    __asm
        clr  _EA
        mov  _IEN0, #0x00
        mov  _IEN1, #0x00
        mov  _T2CON, #0x00
        mov  _RSTSTAT, #0x00
        mov  _B, #0xA5
        mov  a, #0x5A
        ljmp 0x7B00
    __endasm;
}

volatile __data uint8_t g_tick_1ms;
volatile __data uint16_t g_ms;     /* free-running 1 ms tick counter */

void timer2_isr(void) __interrupt(INT_VEC_TIMER2)
{
    TF2 = 0;
    g_tick_1ms = 1u;
    g_ms++;
}

/* Timer2-based timestamp in 0.5 us units (wraps every ~32 ms) for on-device timing */
uint16_t app_timestamp(void)
{
    uint8_t h, l;
    uint16_t ms;
    __bit ea = EA;
    EA = 0;
    h = TH2;
    l = TL2;
    if (TF2) {                     /* overflow pending: count it and re-read */
        h = TH2;
        l = TL2;
        ms = (uint16_t)(g_ms + 1u);
    } else {
        ms = g_ms;
    }
    EA = ea;
    return (uint16_t)(ms * 2000u + (uint16_t)((((uint16_t)h << 8) | l) - 0xF82Fu));
}

static void delay_loops(uint16_t loops)
{
    while (loops--) {
        __asm
            nop
        __endasm;
    }
}

static void delay_ms_boot(uint8_t ms)
{
    while (ms--) {
        wdt_kick();
        delay_loops(2000u);
    }
}

static void clock_and_ldo_init(void)
{
    wdt_kick();
    REGCON = REGCON_REGEN;
    delay_loops(120u);
    CLKCON = CLKCON_HFON;
    delay_loops(120u);
    PLLCON = PLLCON_PLLON;
    delay_loops(400u);
    wdt_kick();
    PLLCON = (uint8_t)(PLLCON_PLLON | PLLCON_PLLFS);
    CLKCON = (uint8_t)(CLKCON_HFON | CLKCON_FS);
}

static void gpio_init(void)
{
    PCON = 0u;
    SCON = 0u;
    /* Board defaults, with every button pin set as input (pull-ups on) */
    P0CR = 0x5Cu;                 /* P0.5, P0.7 buttons in            */
    P1CR = 0x3Fu;
    P2CR = 0x3Fu;
    P3CR = 0x38u;
    P4CR = 0xE3u;                 /* P4.2, P4.3 buttons in            */
    P5CR = 0x87u;                 /* P5.3, P5.4 wheel in              */
    P6CR = 0xF8u;                 /* P6.3..5 LED out, P6.6/7 as board, P6.0 NCS released, P6.1 button in */
    P7CR = 0x28u;                 /* P7.0, P7.6, P7.7 buttons in; P7.1/P7.3 sensor */

    P0PCR = 0xFCu;
    P1PCR = 0x3Fu;
    P2PCR = 0x30u;
    P3PCR = 0x3Fu;
    P4PCR = 0x7Fu;
    P5PCR = 0x7Fu;
    P6PCR = 0xFEu;
    P7PCR = 0xEBu;                /* also pull-ups on the sensor lines P7.1, P7.3 */

    P0 = 0x00u | 0xA0u;
    P1 = 0x00u;
    P2 = 0x20u;
    P3 = 0x07u;
    P4 = 0x80u | 0x0Cu;
    P5 = 0x18u;
    P6 = 0x3Fu;                   /* LEDs off (active low), NCS high  */
    P7 = 0xEBu;

    DRVCON = 0x05u; P1DRV = 0x00u;
    DRVCON = 0x45u; P2DRV = 0x00u;
    DRVCON = 0x85u; P3DRV = 0x00u;
    DRVCON = 0xC5u; P5DRV = 0x00u;
    DRVCON = 0x00u;
}

static void timer2_init(void)
{
    T2CON  = 0x00u;
    T2MOD  = 0x00u;
    RCAP2L = 0x2Fu;               /* 65536 - 2001 ticks @ 2 MHz = 1 ms */
    RCAP2H = 0xF8u;
    TL2    = 0x2Fu;
    TH2    = 0xF8u;
    TF2    = 0;
    ET2    = 1;
    TR2    = 1;
}

/* ----------------------------------------------------------------- inputs ---- */

/* Pin sampling is done with INSCON bank bit 6 set, as the board firmware does. */
uint8_t input_read_buttons_raw(void)
{
    uint8_t b = 0u;
    __bit saved_ea = EA;
    EA = 0;
    INSCON |= 0x40u;
    if (!PIN_BTN0) { b |= 0x01u; }
    if (!PIN_BTN1) { b |= 0x02u; }
    if (!PIN_BTN2) { b |= 0x04u; }
    if (!PIN_BTN3) { b |= 0x08u; }
    if (!PIN_BTN4) { b |= 0x10u; }
    if (!PIN_BTN5) { b |= 0x20u; }
    if (!PIN_BTN6) { b |= 0x40u; }
    if (!PIN_BTN7) { b |= 0x80u; }
    INSCON &= 0x3Fu;
    EA = saved_ea;
    return b;
}

static uint8_t read_wheel_ab(void)
{
    uint8_t s = 0u;
    __bit saved_ea = EA;
    EA = 0;
    INSCON |= 0x40u;
    if (PIN_WHEEL_A) { s |= 1u; }
    if (PIN_WHEEL_B) { s |= 2u; }
    INSCON &= 0x3Fu;
    EA = saved_ea;
    return s;
}

/* Hold any button while plugging in (60 ms) -> ISP */
static void check_boot_recovery(void)
{
    uint8_t i;
    delay_ms_boot(5u);
    for (i = 0u; i < 60u; i++) {
        if (input_read_buttons_raw() == 0u) {
            return;
        }
        delay_ms_boot(1u);
    }
    isp_jump();
}

__xdata uint8_t g_btn_stable;      /* debounced state, bit per input */
__xdata uint8_t g_btn_raw;
static __xdata uint8_t s_db_lock[NUM_BUTTONS];

/* Eager debounce: a change is accepted at once, then that input is locked for N ms */
static uint8_t scan_buttons_1ms(void)
{
    uint8_t raw = input_read_buttons_raw();
    uint8_t i, m = 1u, chg = 0u;
    uint8_t lock = g_cfg[CFGO_DEBOUNCE];

    g_btn_raw = raw;
    for (i = 0u; i < NUM_BUTTONS; i++, m = (uint8_t)(m << 1)) {
        if (s_db_lock[i]) {
            s_db_lock[i]--;
            continue;
        }
        if ((raw ^ g_btn_stable) & m) {
            g_btn_stable ^= m;
            chg |= m;
            s_db_lock[i] = lock;
        }
    }
    return chg;
}

static __xdata uint8_t s_wheel_prev;
static __xdata int8_t  s_wheel_q;
__xdata int8_t g_wheel_acc;

/* Quarter-step table indexed by (prev << 2) | cur; this encoder has a detent at 00 and at 11 */
static const __code int8_t k_qdec[16] = {
    0, 1, -1, 0,
    -1, 0, 0, 1,
    1, 0, 0, -1,
    0, -1, 1, 0
};

static void poll_wheel(void)
{
    uint8_t cur = read_wheel_ab();
    if (cur == s_wheel_prev) {
        return;
    }
    s_wheel_q += k_qdec[(uint8_t)((s_wheel_prev << 2) | cur)];
    s_wheel_prev = cur;
    if (cur == 0u || cur == 3u) {
        if (s_wheel_q >= 2) {
            if (g_wheel_acc < 120) { g_wheel_acc++; }
        } else if (s_wheel_q <= -2) {
            if (g_wheel_acc > -120) { g_wheel_acc--; }
        }
        s_wheel_q = 0;
    }
}

/* -------------------------------------------------------------------- LED ---- */

static __xdata uint8_t s_led_color;
static __xdata uint8_t s_flash_color;
static __xdata uint8_t s_flash_count;     /* half-periods remaining */
static __xdata uint8_t s_flash_timer;

void led_flash(uint8_t color, uint8_t times)
{
    s_flash_color = color;
    s_flash_count = (uint8_t)(times * 2u);
    s_flash_timer = 0u;
}

static void led_output(uint8_t color)
{
    uint8_t p = (uint8_t)(P6 | LED_MASK_ALL);
    if (color & 1u) { p &= (uint8_t)~LED_MASK_R; }
    if (color & 2u) { p &= (uint8_t)~LED_MASK_G; }
    if (color & 4u) { p &= (uint8_t)~LED_MASK_B; }
    P6 = p;
}

static void led_tick_1ms(void)
{
    uint8_t c = s_led_color;
    if (s_flash_count) {
        if (++s_flash_timer >= 120u) {
            s_flash_timer = 0u;
            s_flash_count--;
        }
        c = (s_flash_count & 1u) ? s_flash_color : 0u;
    } else if (g_cfg[CFGO_FLAGS] & CFG_LED_OFF) {
        c = 0u;
    }
    led_output(c);
}

/* ------------------------------------------------------------ DPI / state ---- */

__xdata uint8_t g_sniper;
static __xdata uint8_t s_cur_cpi;
__xdata uint8_t g_sensor_hold_ms;

uint8_t app_current_cpi(void)
{
    return s_cur_cpi;
}

void app_apply_dpi(void)
{
    g_sns_srad = g_cfg[CFGO_SNS_SRAD] ? g_cfg[CFGO_SNS_SRAD] : SNS_SRAD_DEFAULT;
    uint8_t idx = g_cfg[CFGO_DPI_IDX];
    uint8_t cpi = g_sniper ? g_cfg[CFGO_SNIPER] : g_cfg[(uint8_t)(CFGO_DPI + idx)];
    if (cpi != s_cur_cpi) {
        s_cur_cpi = cpi;
        sensor_set_cpi(cpi);
    }
    s_led_color = g_sniper ? 7u : g_cfg[(uint8_t)(CFGO_DPI_COLOR + idx)];
}

static void dpi_op(uint8_t op, uint8_t arg)
{
    uint8_t n = g_cfg[CFGO_DPI_COUNT];
    uint8_t idx = g_cfg[CFGO_DPI_IDX];
    if (op == DPI_OP_CYCLE) {
        idx = (uint8_t)(idx + 1u);
        if (idx >= n) { idx = 0u; }
    } else if (op == DPI_OP_UP) {
        if ((uint8_t)(idx + 1u) < n) { idx++; }
    } else if (op == DPI_OP_DOWN) {
        if (idx) { idx--; }
    } else if (op == DPI_OP_SET) {
        if (arg < n) { idx = arg; }
    }
    g_cfg[CFGO_DPI_IDX] = idx;
    app_apply_dpi();
}

/* ------------------------------------------------------------------ macro ---- */

static __xdata uint8_t s_m_slot;          /* 0xFF = idle (set in main) */
static __xdata uint8_t s_m_step;
static __xdata uint8_t s_m_wait;
static __xdata uint8_t s_m_mode;
static __xdata uint8_t s_m_trigger;       /* button index that started it, 0xFF = host */
static __xdata uint8_t s_m_toggle_on;
__xdata uint8_t g_m_keys[6];
__xdata uint8_t g_m_mods;
__xdata uint8_t g_m_btn;
__xdata uint16_t g_m_consumer;
static __xdata uint8_t s_m_consumer_hold;

static void macro_release_all(void)
{
    uint8_t i;
    for (i = 0u; i < 6u; i++) { g_m_keys[i] = 0u; }
    g_m_mods = 0u;
    g_m_btn = 0u;
    g_m_consumer = 0u;
    s_m_consumer_hold = 0u;
}

void macro_stop(void)
{
    s_m_slot = 0xFFu;
    s_m_toggle_on = 0u;
    macro_release_all();
}

void macro_start(uint8_t slot, uint8_t mode, uint8_t trigger)
{
    if (slot >= MACRO_SLOTS || g_macros[slot][0] == 0u) {
        return;
    }
    macro_release_all();
    s_m_slot = slot;
    s_m_step = 0u;
    s_m_wait = 0u;
    s_m_mode = mode;
    s_m_trigger = trigger;
}

uint8_t macro_slot_active(void)
{
    return s_m_slot;
}

static void mkey(uint8_t code, uint8_t down)
{
    uint8_t i;
    if (code >= 0xE0u && code <= 0xE7u) {
        uint8_t m = (uint8_t)(1u << (code - 0xE0u));
        if (down) { g_m_mods |= m; } else { g_m_mods &= (uint8_t)~m; }
        return;
    }
    for (i = 0u; i < 6u; i++) {
        if (down && g_m_keys[i] == 0u) { g_m_keys[i] = code; return; }
        if (!down && g_m_keys[i] == code) { g_m_keys[i] = 0u; }
    }
}

static void macro_tick_1ms(void)
{
    const __xdata uint8_t *m;
    uint8_t op, code;

    if (s_m_consumer_hold) {
        if (--s_m_consumer_hold == 0u) { g_m_consumer = 0u; }
    }
    if (s_m_slot == 0xFFu) {
        return;
    }
    if (s_m_wait) {
        s_m_wait--;
        return;
    }
    m = g_macros[s_m_slot];
    if (s_m_step >= m[0]) {
        /* end of sequence: repeat or finish */
        uint8_t again = 0u;
        if (s_m_mode == MACRO_MODE_HOLD && s_m_trigger < NUM_BUTTONS &&
            (g_btn_stable & (uint8_t)(1u << s_m_trigger))) {
            again = 1u;
        } else if (s_m_mode == MACRO_MODE_TOGGLE && s_m_toggle_on) {
            again = 1u;
        }
        if (again) {
            macro_release_all();
            s_m_step = 0u;
            s_m_wait = 1u;
        } else {
            macro_stop();
        }
        return;
    }
    m += (uint8_t)(1u + s_m_step * 3u);
    op = m[0];
    code = m[1];
    s_m_wait = m[2];
    s_m_step++;
    if (op == MSTEP_KEY_DOWN)       { mkey(code, 1u); }
    else if (op == MSTEP_KEY_UP)    { mkey(code, 0u); }
    else if (op == MSTEP_BTN_DOWN)  { g_m_btn |= (uint8_t)(code & 0x1Fu); }
    else if (op == MSTEP_BTN_UP)    { g_m_btn &= (uint8_t)~code; }
    else if (op == MSTEP_CONSUMER)  { g_m_consumer = code; s_m_consumer_hold = 20u; }
}

/* ---------------------------------------------------------- button actions ---- */

__xdata uint8_t g_ka_on;

static void on_button_edge(uint8_t i, uint8_t down)
{
    const __xdata uint8_t *a = CFG_ACTION(i);
    uint8_t t = a[0];

    if (t == ACT_DPI) {
        if (a[1] == DPI_OP_SNIPER) {
            g_sniper = down;
            app_apply_dpi();
        } else if (down) {
            dpi_op(a[1], a[2]);
        }
    } else if (t == ACT_MACRO) {
        if (down) {
            if (a[2] == MACRO_MODE_TOGGLE) {
                if (s_m_slot == a[1] && s_m_toggle_on) {
                    s_m_toggle_on = 0u;       /* finish the current pass, then stop */
                } else {
                    macro_start(a[1], MACRO_MODE_TOGGLE, i);
                    s_m_toggle_on = 1u;
                }
            } else {
                macro_start(a[1], a[2], i);
            }
        }
    } else if (t == ACT_KEEPAWAKE) {
        if (down) {
            g_cfg[CFGO_FLAGS] ^= CFG_KA_ENABLE;
            led_flash((g_cfg[CFGO_FLAGS] & CFG_KA_ENABLE) ? 2u : 1u, 2u);
        }
    } else if (t == ACT_POLL) {
        if (down) {
            uint8_t d = g_cfg[CFGO_POLL_DIV];
            d = (d >= 8u) ? 1u : (uint8_t)(d << 1);
            g_cfg[CFGO_POLL_DIV] = d;
            led_flash(4u, (d == 1u) ? 4u : (d == 2u) ? 3u : (d == 4u) ? 2u : 1u);
        }
    }
}

/* ---------------------------------------------------------------- reports ---- */

static __xdata int16_t  s_acc_x, s_acc_y;
static __xdata uint8_t  s_mouse_rep[7];
static __xdata uint8_t  s_prev_btn;
static __xdata uint8_t  s_kbd_rep[9];
static __xdata uint8_t  s_prev_kbd[9];
static __xdata uint8_t  s_cons_rep[3];
static __xdata uint16_t s_prev_cons;
static __xdata uint8_t  s_poll_ctr;
__xdata uint16_t g_idle_ms;
__xdata uint16_t g_idle_s;
__xdata int16_t  g_live_dx, g_live_dy;
__xdata int8_t   g_live_wheel;
static __xdata uint8_t s_ka_phase;
static __xdata uint8_t s_ka_timer;
static __xdata int8_t  s_ka_move;

static void add_motion(int16_t dx, int16_t dy)
{
    int16_t t;
    uint8_t f = g_cfg[CFGO_FLAGS];
    if (f & CFG_SWAP_XY)  { t = dx; dx = dy; dy = t; }
    if (f & CFG_INVERT_X) { dx = (int16_t)-dx; }
    if (f & CFG_INVERT_Y) { dy = (int16_t)-dy; }
    s_acc_x += dx;
    s_acc_y += dy;
    if (s_acc_x > 32000)  { s_acc_x = 32000; }
    if (s_acc_x < -32000) { s_acc_x = -32000; }
    if (s_acc_y > 32000)  { s_acc_y = 32000; }
    if (s_acc_y < -32000) { s_acc_y = -32000; }
    g_live_dx += dx;
    g_live_dy += dy;
}

static uint8_t compute_mouse_buttons(void)
{
    uint8_t i, m = 1u, out = g_m_btn;
    for (i = 0u; i < NUM_BUTTONS; i++, m = (uint8_t)(m << 1)) {
        const __xdata uint8_t *a = CFG_ACTION(i);
        if ((g_btn_stable & m) && a[0] == ACT_MOUSE) {
            out |= a[1];
        }
    }
    return (uint8_t)(out & 0x1Fu);
}

static void build_kbd_and_consumer(void)
{
    uint8_t i, m = 1u, n = 0u, k;
    uint16_t cons = g_m_consumer;

    s_kbd_rep[0] = REPORT_ID_KEYBOARD;
    s_kbd_rep[1] = g_m_mods;
    s_kbd_rep[2] = 0u;
    for (i = 3u; i < 9u; i++) { s_kbd_rep[i] = 0u; }
    for (i = 0u; i < 6u; i++) {
        if (g_m_keys[i] && n < 6u) { s_kbd_rep[(uint8_t)(3u + n)] = g_m_keys[i]; n++; }
    }
    for (i = 0u; i < NUM_BUTTONS; i++, m = (uint8_t)(m << 1)) {
        const __xdata uint8_t *a = CFG_ACTION(i);
        if (!(g_btn_stable & m)) {
            continue;
        }
        if (a[0] == ACT_KEY) {
            s_kbd_rep[1] |= a[1];
            k = a[2];
            if (k && n < 6u) { s_kbd_rep[(uint8_t)(3u + n)] = k; n++; }
        } else if (a[0] == ACT_CONSUMER) {
            cons = (uint16_t)a[1] | ((uint16_t)a[2] << 8);
        }
    }
    s_cons_rep[0] = REPORT_ID_CONSUMER;
    s_cons_rep[1] = (uint8_t)(cons & 0xFFu);
    s_cons_rep[2] = (uint8_t)(cons >> 8);
}

static void send_ep2_reports(void)
{
    uint8_t i, diff = 0u;
    uint16_t cons;

    build_kbd_and_consumer();
    for (i = 1u; i < 9u; i++) {
        if (s_kbd_rep[i] != s_prev_kbd[i]) { diff = 1u; break; }
    }
    if (diff) {
        if (usb_try_send_ep2(s_kbd_rep, 9u)) {
            for (i = 0u; i < 9u; i++) { s_prev_kbd[i] = s_kbd_rep[i]; }
        }
        return; /* one EP2 report per tick */
    }
    cons = (uint16_t)s_cons_rep[1] | ((uint16_t)s_cons_rep[2] << 8);
    if (cons != s_prev_cons) {
        if (usb_try_send_ep2(s_cons_rep, 3u)) {
            s_prev_cons = cons;
        }
    }
}

static void keepawake_tick_1ms(void)
{
    uint16_t interval;
    if (s_ka_phase) {
        if (++s_ka_timer >= 40u) {   /* move back after 40 ms: net zero */
            s_ka_timer = 0u;
            if (s_ka_phase == 1u) {
                s_ka_move = (int8_t)-(int8_t)g_cfg[CFGO_KA_DIST];
                s_ka_phase = 2u;
            } else {
                s_ka_phase = 0u;
            }
        }
        return;
    }
    if (!(g_cfg[CFGO_FLAGS] & CFG_KA_ENABLE) || !g_usb_configured) {
        return;
    }
    interval = (uint16_t)g_cfg[CFGO_KA_INTERVAL] | ((uint16_t)g_cfg[CFGO_KA_INTERVAL + 1u] << 8);
    if (g_idle_s >= interval) {
        g_idle_s  = 0u;
        g_idle_ms = 0u;
        s_ka_move  = (int8_t)g_cfg[CFGO_KA_DIST];
        s_ka_phase = 1u;
        s_ka_timer = 0u;
    }
}

static void report_tick_1ms(uint8_t activity)
{
    uint8_t btn, send;
    int16_t x, y;
    int8_t w, raw;

    if (activity) {
        g_idle_ms = 0u;
        g_idle_s  = 0u;
    } else if (++g_idle_ms >= 1000u) {
        g_idle_ms = 0u;
        if (g_idle_s < 0xFFFFu) { g_idle_s++; }
    }

    send_ep2_reports();

    if (++s_poll_ctr < g_cfg[CFGO_POLL_DIV]) {
        return;
    }
    s_poll_ctr = 0u;

    if (s_ka_move) {
        s_acc_x += s_ka_move;
        s_ka_move = 0;
    }

    btn = compute_mouse_buttons();
    raw = g_wheel_acc;              /* only the main loop touches the wheel counter */
    w = (g_cfg[CFGO_FLAGS] & CFG_WHEEL_INV) ? (int8_t)-raw : raw;
    send = (btn != s_prev_btn) || s_acc_x || s_acc_y || w;
    if (!send) {
        return;
    }
    x = s_acc_x;
    y = s_acc_y;
    s_mouse_rep[0] = btn;
    s_mouse_rep[1] = (uint8_t)((uint16_t)x & 0xFFu);
    s_mouse_rep[2] = (uint8_t)((uint16_t)x >> 8);
    s_mouse_rep[3] = (uint8_t)((uint16_t)y & 0xFFu);
    s_mouse_rep[4] = (uint8_t)((uint16_t)y >> 8);
    s_mouse_rep[5] = (uint8_t)w;
    s_mouse_rep[6] = 0u;
    if (usb_try_send_mouse(s_mouse_rep)) {
        s_prev_btn = btn;
        s_acc_x = 0;
        s_acc_y = 0;
        g_wheel_acc = (int8_t)(g_wheel_acc - raw);
        g_live_wheel += w;
    }
}

static void reset_report_state(void)
{
    uint8_t i;
    s_prev_btn = 0xFFu;
    for (i = 0u; i < 9u; i++) { s_prev_kbd[i] = 0xFFu; }
    s_prev_cons = 0xFFFFu;
    s_acc_x = 0;
    s_acc_y = 0;
}

/* ------------------------------------------------------- first-boot marker ---- */

#define BOOT_MARK_ADDR   0x6600u
#define BOOT_MARK_SECTOR 0x33u

static uint8_t boot_verified(void)
{
    return (*(const __code uint8_t *)BOOT_MARK_ADDR == 0xA5u) ? 1u : 0u;
}

static void boot_mark_verified(void)
{
    __bit saved_ea = EA;
    EA = 0;
    FLASHCON  = 0u;
    XPAGE     = (uint8_t)(BOOT_MARK_ADDR >> 8);
    IB_OFFSET = (uint8_t)(BOOT_MARK_ADDR & 0xFFu);
    IB_DATA   = 0xA5u;
    IB_CON1   = 0x6Eu;
    IB_CON2   = 0x05u;
    IB_CON3   = 0x0Au;
    IB_CON4   = 0x09u;
    IB_CON5   = 0x06u;
    __asm
        nop
        nop
        nop
        nop
    __endasm;
    IB_CON1 = 0u;
    IB_CON2 = 0u;
    IB_CON3 = 0u;
    IB_CON4 = 0u;
    IB_CON5 = 0u;
    XPAGE   = 0u;
    EA = saved_ea;
}

/* ------------------------------------------------------------------- main ---- */

/* Time spent in this tick's work, in Timer2 counts (0.5 us each, 2000 = a full 1 ms tick) */
__xdata uint16_t g_tick_load;
__xdata uint16_t g_tick_load_max;

static void measure_tick_load(void)
{
    uint8_t h, l;
    uint16_t t;
    do {
        h = TH2;
        l = TL2;
    } while (h != TH2);
    t = (uint16_t)((((uint16_t)h << 8) | l) - 0xF82Fu);
    g_tick_load = t;
    if (t > g_tick_load_max) {
        g_tick_load_max = t;
    }
}

/* first-boot failsafe state (globals so the simulator tests can reach them) */
__xdata uint16_t g_boot_ms;
__xdata uint16_t g_cfg_ms;
__xdata uint8_t  g_boot_verified;

void main(void)
{
    __xdata int16_t dx, dy;
    uint8_t chg, i, m, activity;

    EA = 0;
    clock_and_ldo_init();
    gpio_init();
    check_boot_recovery();          /* must stay first: recovery path for a bad build */

    s_m_slot = 0xFFu;
    config_load();
    g_sns_srad = g_cfg[CFGO_SNS_SRAD] ? g_cfg[CFGO_SNS_SRAD] : SNS_SRAD_DEFAULT;
    s_wheel_prev = read_wheel_ab();
    sensor_init(g_cfg[(uint8_t)(CFGO_DPI + g_cfg[CFGO_DPI_IDX])]);
    s_cur_cpi = 0u;
    app_apply_dpi();
    if (!g_sns_ok) {
        led_flash(1u, 5u);          /* red x5: sensor did not answer with the expected ID */
    }
    reset_report_state();
    g_boot_verified = boot_verified();
    g_boot_ms = 0u;
    g_cfg_ms  = 0u;
    timer2_init();
    usb_init();
    EA = 1;

    while (1) {
        wdt_kick();

        if (g_usb_isp_requested) {
            isp_jump();
        }
        if (g_usb_reset_seen) {
            g_usb_reset_seen = 0u;
            reset_report_state();
        }
        if (g_vreq_pending) {
            vendor_process();
        }

        poll_wheel();

        if (!g_tick_1ms) {
            continue;
        }
        g_tick_1ms = 0u;

        /* first boot after flashing: no enumeration within 10 s -> back to ISP */
        if (!g_boot_verified) {
            if (g_usb_configured) {
                if (++g_cfg_ms >= 3000u) {
                    boot_mark_verified();
                    g_boot_verified = 1u;
                }
            } else {
                g_cfg_ms = 0u;
                if (++g_boot_ms >= 10000u) {
                    isp_jump();
                }
            }
        }

        chg = scan_buttons_1ms();
        activity = chg ? 1u : 0u;
        for (i = 0u, m = 1u; i < NUM_BUTTONS; i++, m = (uint8_t)(m << 1)) {
            if (chg & m) {
                on_button_edge(i, (g_btn_stable & m) ? 1u : 0u);
            }
        }

        if (g_sensor_hold_ms) {
            g_sensor_hold_ms--;     /* host is talking to the sensor: pause motion reads */
        } else if (sensor_read_motion(&dx, &dy)) {
            add_motion(dx, dy);
            activity = 1u;
        }
        poll_wheel();               /* sample again after the ~0.3 ms sensor transfer */
        if (g_wheel_acc) {
            activity = 1u;
        }

        macro_tick_1ms();
        keepawake_tick_1ms();
        report_tick_1ms(activity);
        led_tick_1ms();
        measure_tick_load();
    }
}
