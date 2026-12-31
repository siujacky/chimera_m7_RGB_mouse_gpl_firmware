/* SPDX-License-Identifier: GPL-3.0-or-later */
/*
 * State shared between main.c, usb.c, led.c and vendor.c.
 *
 * Copyright (C) 2026 Mouse GPL Contributors
 */
#ifndef MOUSE_APP_H
#define MOUSE_APP_H

#include <stdint.h>

extern __data  uint8_t  g_btn_raw;
extern __xdata uint8_t  g_btn_stable;
extern __data  uint8_t  g_sniper;
extern __bit            g_dpi_shift;
extern __data  uint8_t  g_sensor_hold_ms;
extern __data  uint8_t  g_mouse_btns;
extern __xdata uint8_t  g_kbd_rep[9];
extern __xdata uint8_t  g_cons_rep[3];
extern __xdata uint16_t g_idle_s;
extern __xdata int16_t  g_live_dx, g_live_dy;
extern __xdata int8_t   g_live_wheel;
extern __xdata uint16_t g_tick_load_max;

extern volatile __data uint16_t g_ms;
void     isp_jump(void) __naked;
uint16_t app_timestamp(void);
uint8_t  app_current_cpi(void);
void     app_apply_dpi(void);
void     keepawake_start_demo(void);
void     led_flash(uint8_t color, uint8_t times);
void     macro_start(uint8_t slot, uint8_t mode, uint8_t trigger);
void     macro_stop(void);
uint8_t  macro_slot_active(void);

#endif /* MOUSE_APP_H */
