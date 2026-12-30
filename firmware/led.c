/* SPDX-License-Identifier: GPL-3.0-or-later */
/*
 * LED driver and effects for the 7 RGB LEDs (see led.h for the wiring).
 *
 * The board multiplexes the LEDs: one colour row is switched on at a time (P6.3/4/5 low) while
 * the seven PWM columns carry that colour's brightness for each LED. The PWM4 timer interrupt
 * moves to the next row every ~300 us (about 1.1 kHz per full frame, no visible flicker).
 *
 * Copyright (C) 2026 Mouse GPL Contributors
 */
#include "led.h"
#include "sh68f90x.h"
#include "protocol.h"
#include "config.h"
#include "app.h"

/* ---- PWM block (XRAM-mapped). Channel control: bit 7 runs the group (channel 0 register),
 *      bit 3 drives the pin, bits 0-2 clock divider. Output is active from DUTY1 to DUTY2. ---- */
#define PWMX(a) (*(volatile __xdata uint8_t *)(a))
#define PWM00CON   PWMX(0xFF80)
#define PWM01CON   PWMX(0xFF81)
#define PWM02CON   PWMX(0xFF82)
#define PWM10CON   PWMX(0xFF86)
#define PWM11CON   PWMX(0xFF87)
#define PWM12CON   PWMX(0xFF88)
#define PWM13CON   PWMX(0xFF89)
#define PWM0PERDL  PWMX(0xFF98)
#define PWM1PERDL  PWMX(0xFF99)
#define PWM0PERDH  PWMX(0xFF9C)
#define PWM1PERDH  PWMX(0xFF9D)
#define DUTY1L(ch) PWMX(0xFFA0u + (ch))
#define DUTY1H(ch) PWMX(0xFFB8u + (ch))
#define DUTY2L(ch) PWMX(0xFFD0u + (ch))
#define DUTY2H(ch) PWMX(0xFFE8u + (ch))

/* PWM4 is SFR-mapped and only used as the row timer */
__sfr __at(0xDA) PWM40CON;
__sfr __at(0xDB) PWM41CON;
__sfr __at(0xDC) PWM42CON;
__sfr __at(0xDD) PWM4PERDL;
__sfr __at(0xDE) PWM4PERDH;
#define PWM4_INT_FLAG 0x20u
#define IEN1_EPWM4    0x20u

#define ROW_MASK_ALL 0x38u

__xdata uint8_t g_led_fb[LED_ROWS][8];
__xdata uint8_t g_led_test;
__xdata uint8_t g_led_btn_changed;
static __data uint8_t s_row;
/* per-LED overrides set by the host (see led_override) */
static __xdata uint8_t s_ov_style[NUM_LEDS];
static __xdata uint8_t s_ov_rgb[NUM_LEDS][3];
static __xdata uint8_t s_ov_phase;         /* +1 every 10 ms */

/* ------------------------------------------------------------ interrupt ---- */
/* No function calls in here: ISRs must not share code with the main loop (SDCC overlays). */
void led_isr(void) __interrupt(INT_VEC_PWM4)
{
    __xdata uint8_t *fb;

    PWM40CON &= (uint8_t)~PWM4_INT_FLAG;
    P6 |= ROW_MASK_ALL;                        /* all rows off while the columns change */

    PWM00CON &= 0x77u; PWM01CON &= 0xF7u; PWM02CON &= 0xF7u;
    PWM10CON &= 0x77u; PWM11CON &= 0xF7u; PWM12CON &= 0xF7u; PWM13CON &= 0xF7u;

    fb = g_led_fb[s_row];
    DUTY2L(6u) = fb[0];                        /* LED 0..3: PWM10..13 (P2.0..P2.3) */
    DUTY2L(7u) = fb[1];
    DUTY2L(8u) = fb[2];
    DUTY2L(9u) = fb[3];
    DUTY2L(0u) = fb[4];                        /* LED 4..6: PWM00..02 (P3.0..P3.2) */
    DUTY2L(1u) = fb[5];
    DUTY2L(2u) = fb[6];

    PWM00CON |= 0x88u; PWM01CON |= 0x08u; PWM02CON |= 0x08u;
    PWM10CON |= 0x88u; PWM11CON |= 0x08u; PWM12CON |= 0x08u; PWM13CON |= 0x08u;

    P6 &= (uint8_t)~(uint8_t)(0x08u << s_row); /* row 0 = P6.3, 1 = P6.4, 2 = P6.5 */
    if (++s_row >= LED_ROWS) {
        s_row = 0u;
    }
}

void led_init(void)
{
    uint8_t i;

    for (i = 0u; i < 8u; i++) {
        g_led_fb[0][i] = 0u; g_led_fb[1][i] = 0u; g_led_fb[2][i] = 0u;
    }
    /* groups 0 and 1: SYSCLK/4, period 255 (~23.5 kHz), both duty edges at 0 */
    PWM00CON = 0x02u; PWM01CON = 0u; PWM02CON = 0u;
    PWM10CON = 0x82u; PWM11CON = 0u; PWM12CON = 0u; PWM13CON = 0u;
    PWM0PERDH = 0u; PWM0PERDL = 0xFFu;
    PWM1PERDH = 0u; PWM1PERDL = 0xFFu;
    for (i = 0u; i < 12u; i++) {
        DUTY1L(i) = 0u; DUTY1H(i) = 0u; DUTY2L(i) = 0u; DUTY2H(i) = 0u;
    }
    /* PWM4 as the row timer: period 0x384 at divider 3 (~300 us), interrupt on */
    PWM40CON = 0x03u; PWM41CON = 0u; PWM42CON = 0u;
    PWM4PERDH = 0x03u;
    PWM4PERDL = 0x84u;
    PWM40CON = 0xC3u;
    s_row = 0u;
    for (i = 0u; i < NUM_LEDS; i++) {
        s_ov_style[i] = 0u;
    }
    IEN1 |= IEN1_EPWM4;
}

/* -------------------------------------------------------------- effects ---- */

static __xdata uint16_t s_phase;
static __xdata uint8_t  s_frame_ms;
static __xdata uint8_t  s_react;
static __xdata uint8_t  s_ind_ticks;       /* DPI indication, 10 ms units */
static __xdata uint8_t  s_flash_color;
static __xdata uint8_t  s_flash_count;     /* half-periods remaining */
static __xdata uint8_t  s_flash_timer;
static __xdata uint8_t  s_hold;            /* 1 = LED mode button held, 2 = hold consumed */
static __xdata uint16_t s_hold_ms;
static __xdata uint8_t  s_r, s_g, s_b;     /* colour scratch (no pointer arguments) */

void led_flash(uint8_t color, uint8_t times)
{
    s_flash_color = color;
    s_flash_count = (uint8_t)(times * 2u);
    s_flash_timer = 0u;
}

void led_show_dpi(void)
{
    s_ind_ticks = 80u;                     /* 800 ms */
}

void led_on_press(void)
{
    s_react = 255u;
}

static void color3(uint8_t c)
{
    s_r = (c & 1u) ? 255u : 0u;
    s_g = (c & 2u) ? 255u : 0u;
    s_b = (c & 4u) ? 255u : 0u;
}

static void dpi_color(void)
{
    color3(g_sniper ? 7u : g_cfg[(uint8_t)(CFGO_DPI_COLOR + g_cfg[CFGO_DPI_IDX])]);
}

static void custom_color(void)
{
    s_r = g_cfg[CFGO_LED_RGB];
    s_g = g_cfg[CFGO_LED_RGB + 1u];
    s_b = g_cfg[CFGO_LED_RGB + 2u];
}

/* hue 0..255 -> fully saturated colour */
static void wheel(uint8_t h)
{
    uint8_t x;
    if (h < 85u) {
        x = (uint8_t)(h * 3u);
        s_r = (uint8_t)(255u - x); s_g = x; s_b = 0u;
    } else if (h < 170u) {
        x = (uint8_t)((uint8_t)(h - 85u) * 3u);
        s_r = 0u; s_g = (uint8_t)(255u - x); s_b = x;
    } else {
        x = (uint8_t)((uint8_t)(h - 170u) * 3u);
        s_r = x; s_g = 0u; s_b = (uint8_t)(255u - x);
    }
}

static uint8_t scale8(uint8_t v, uint8_t k)
{
    return (uint8_t)(((uint16_t)v * k + 255u) >> 8);
}

/* perceptual curve + global brightness -> PWM duty */
static uint8_t duty(uint8_t v)
{
    return scale8(scale8(v, v), g_cfg[CFGO_LED_BRIGHT]);
}

static void put(uint8_t i, uint8_t level)
{
    g_led_fb[0][i] = duty(scale8(s_r, level));
    g_led_fb[1][i] = duty(scale8(s_g, level));
    g_led_fb[2][i] = duty(scale8(s_b, level));
}

static void put_all(uint8_t level)
{
    uint8_t i;
    for (i = 0u; i < NUM_LEDS; i++) {
        put(i, level);
    }
}

static uint8_t triangle(uint8_t p)
{
    return (p < 128u) ? (uint8_t)(p << 1) : (uint8_t)((uint8_t)(255u - p) << 1);
}

static void render_test(void)
{
    uint8_t i, r, t = g_led_test;
    for (r = 0u; r < LED_ROWS; r++) {
        for (i = 0u; i < NUM_LEDS; i++) {
            uint8_t on = 0u;
            if (t >= 1u && t <= 3u)        { on = (r == (uint8_t)(t - 1u)); }
            else if ((t & 0xF0u) == 0x10u) { on = (i == (t & 0x0Fu)); }
            else if (t == 0x20u)           { on = 1u; }
            g_led_fb[r][i] = on ? 255u : 0u;
        }
    }
}

static void render_base(void)
{
    uint8_t i, p8, mode = g_cfg[CFGO_LED_MODE];
    uint8_t off = (g_cfg[CFGO_FLAGS] & CFG_LED_OFF) || mode == LED_MODE_OFF;

    if (g_led_test) { render_test(); return; }

    if (s_flash_count) {                   /* status flashes win over everything */
        color3((s_flash_count & 1u) ? s_flash_color : 0u);
        put_all(255u);
        return;
    }
    if (g_sniper || s_ind_ticks) {         /* DPI / sniper indication, also when LEDs are off */
        dpi_color();
        put_all(255u);
        return;
    }
    if (off) {
        color3(0u);
        put_all(0u);
        return;
    }

    p8 = (uint8_t)(s_phase >> 8);
    switch (mode) {
    case LED_MODE_DPI:
        dpi_color(); put_all(255u); break;
    case LED_MODE_BREATHE:
        dpi_color(); put_all(triangle(p8)); break;
    case LED_MODE_SPECTRUM:
        wheel(p8); put_all(255u); break;
    case LED_MODE_WAVE:
        for (i = 0u; i < NUM_LEDS; i++) {
            wheel((uint8_t)(p8 + (uint8_t)(i * 36u)));
            put(i, 255u);
        }
        break;
    case LED_MODE_CUSTOM:
        custom_color(); put_all(255u); break;
    case LED_MODE_CUSTOM_BR:
        custom_color(); put_all(triangle(p8)); break;
    case LED_MODE_REACTIVE:
        custom_color(); put_all(s_react); break;
    case LED_MODE_COMET: {
        uint8_t head = (uint8_t)(((uint16_t)(uint8_t)(p8 << 2) * NUM_LEDS) >> 8);
        dpi_color();
        for (i = 0u; i < NUM_LEDS; i++) {
            uint8_t d = (uint8_t)((uint8_t)(head + NUM_LEDS - i) % NUM_LEDS);
            put(i, d == 0u ? 255u : d == 1u ? 110u : d == 2u ? 40u : 0u);
        }
        break;
    }
    case LED_MODE_SPEC_BR:
        wheel((uint8_t)(s_phase >> 9)); put_all(triangle(p8)); break;
    default:
        color3(0u); put_all(0u); break;
    }
}

/* ---- per-LED overrides (vendor command): host-controlled lights on top of the effect ---- */

uint8_t led_override(uint8_t mask, uint8_t r, uint8_t g, uint8_t b, uint8_t style)
{
    uint8_t i, active = 0u;
    if (style > LED_OV_BREATHE) { style = LED_OV_STEADY; }
    for (i = 0u; i < NUM_LEDS; i++) {
        if (mask & (uint8_t)(1u << i)) {
            s_ov_style[i]  = style;
            s_ov_rgb[i][0] = r;
            s_ov_rgb[i][1] = g;
            s_ov_rgb[i][2] = b;
        }
        if (s_ov_style[i]) { active |= (uint8_t)(1u << i); }
    }
    return active;
}

/* Overridden LEDs ignore the effect, "lights off" and the global brightness: the host picks
 * the colour, and a notification must stay visible. */
static void render(void)
{
    uint8_t i, st, level;
    render_base();
    if (g_led_test) { return; }
    for (i = 0u; i < NUM_LEDS; i++) {
        st = s_ov_style[i];
        if (!st) { continue; }
        level = 255u;
        if (st == LED_OV_BLINK)        { level = (s_ov_phase & 0x20u) ? 0u : 255u; }   /* 320 ms on / off */
        else if (st == LED_OV_BREATHE) { level = triangle(s_ov_phase); }                /* 2.6 s */
        s_r = scale8(s_ov_rgb[i][0], level);
        s_g = scale8(s_ov_rgb[i][1], level);
        s_b = scale8(s_ov_rgb[i][2], level);
        g_led_fb[0][i] = scale8(s_r, s_r);
        g_led_fb[1][i] = scale8(s_g, s_g);
        g_led_fb[2][i] = scale8(s_b, s_b);
    }
}

static void set_cfg_by_button(uint8_t off, uint8_t v)
{
    g_cfg[off] = v;
    g_led_btn_changed = 1u;
}

void led_button(uint8_t op, uint8_t arg, uint8_t down)
{
    uint8_t v;
    if (op == LED_OP_MODE) {
        if (down) {
            s_hold = 1u;
            s_hold_ms = 0u;
        } else {
            if (s_hold == 1u) {            /* short press: next effect (skipping "off") */
                v = (uint8_t)(g_cfg[CFGO_LED_MODE] + 1u);
                if (v >= LED_MODE_OFF) { v = 0u; }
                set_cfg_by_button(CFGO_LED_MODE, v);
                set_cfg_by_button(CFGO_FLAGS, (uint8_t)(g_cfg[CFGO_FLAGS] & (uint8_t)~CFG_LED_OFF));
            }
            s_hold = 0u;
        }
        return;
    }
    if (!down) { return; }
    if (op == LED_OP_TOGGLE) {
        set_cfg_by_button(CFGO_FLAGS, (uint8_t)(g_cfg[CFGO_FLAGS] ^ CFG_LED_OFF));
    } else if (op == LED_OP_BRIGHT) {
        v = g_cfg[CFGO_LED_BRIGHT];
        v = (v < 64u) ? 64u : (v < 128u) ? 128u : (v < 192u) ? 192u : (v < 255u) ? 255u : 64u;
        set_cfg_by_button(CFGO_LED_BRIGHT, v);
        set_cfg_by_button(CFGO_FLAGS, (uint8_t)(g_cfg[CFGO_FLAGS] & (uint8_t)~CFG_LED_OFF));
    } else if (op == LED_OP_SPEED) {
        v = (uint8_t)(g_cfg[CFGO_LED_SPEED] + 2u);
        if (v > 10u) { v = 2u; }
        set_cfg_by_button(CFGO_LED_SPEED, (uint8_t)(v & 0xFEu));
    } else if (op == LED_OP_SET_MODE && arg < LED_MODES) {
        set_cfg_by_button(CFGO_LED_MODE, arg);
    }
}

void led_tick_1ms(void)
{
    if (s_hold == 1u && ++s_hold_ms >= 1000u) {   /* LED mode button held 1 s: on/off */
        s_hold = 2u;
        set_cfg_by_button(CFGO_FLAGS, (uint8_t)(g_cfg[CFGO_FLAGS] ^ CFG_LED_OFF));
    }
    if (s_flash_count && ++s_flash_timer >= 120u) {
        s_flash_timer = 0u;
        s_flash_count--;
    }
    if (++s_frame_ms < 10u) {
        return;
    }
    s_frame_ms = 0u;
    s_phase += (uint16_t)g_cfg[CFGO_LED_SPEED] * 24u;
    s_ov_phase++;
    if (s_ind_ticks) { s_ind_ticks--; }
    if (s_react) {
        uint8_t d = (uint8_t)(g_cfg[CFGO_LED_SPEED] + 2u);
        s_react = (s_react > d) ? (uint8_t)(s_react - d) : 0u;
    }
    render();
}
