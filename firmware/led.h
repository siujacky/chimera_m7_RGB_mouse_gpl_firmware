/* SPDX-License-Identifier: GPL-3.0-or-later */
/*
 * 7 RGB LEDs, multiplexed: three colour rows (P6.3 / P6.4 / P6.5, active low) and seven
 * hardware PWM columns (PWM10..13 on P2.0..P2.3, PWM00..02 on P3.0..P3.2). The PWM4 period
 * interrupt (~300 us) switches rows; the main loop renders effects into g_led_fb.
 *
 * Copyright (C) 2026 Mouse GPL Contributors
 */
#ifndef MOUSE_LED_H
#define MOUSE_LED_H

#include <stdint.h>

#define NUM_LEDS     7u
#define LED_ROWS     3u
#define INT_VEC_PWM4 12   /* vector 0x0063, IEN1 bit 5 */

extern __idata uint8_t g_led_fb[LED_ROWS][NUM_LEDS]; /* [colour row][led] PWM duty 0..255 */
extern __data  uint8_t g_led_test;                   /* 0 = effects; else a test pattern (vendor) */
extern __data  uint8_t g_led_btn_changed;            /* set when a button changed a saved setting */

void    led_isr(void) __interrupt(INT_VEC_PWM4);

void    led_init(void);
void    led_tick_1ms(void);
void    led_flash(uint8_t color, uint8_t times);     /* color: 3-bit 1 R, 2 G, 4 B */
void    led_show_dpi(void);                          /* brief indication after a DPI change */
void    led_on_press(void);                          /* for the reactive effect */
uint8_t led_override(uint8_t mask, uint8_t r, uint8_t g, uint8_t b, uint8_t style);
uint8_t led_direct(uint8_t mask);
void    led_button(uint8_t op, uint8_t arg, uint8_t down);

#endif /* MOUSE_LED_H */
