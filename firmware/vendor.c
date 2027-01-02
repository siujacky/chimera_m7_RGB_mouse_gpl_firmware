/* SPDX-License-Identifier: GPL-3.0-or-later */
/*
 * Vendor protocol handler (report 8), executed in the main loop so that sensor
 * access and flash writes never run in interrupt context.
 *
 * Copyright (C) 2026 Mouse GPL Contributors
 */
#include "vendor.h"
#include "sh68f90x.h"
#include "protocol.h"
#include "usb.h"
#include "config.h"
#include "sensor.h"
#include "app.h"
#include "led.h"

#define CHUNK_MAX      24u
#define SENSOR_HOLD_MS 250u

static __xdata uint8_t s_resp[REPORT_VENDOR_TOTAL_LEN];

static uint8_t clamp_chunk(uint8_t off, uint8_t n)
{
    uint8_t rem;
    if (off >= CFG_SIZE) {
        return 0u;
    }
    if (n > CHUNK_MAX) {
        n = CHUNK_MAX;
    }
    rem = (uint8_t)(CFG_SIZE - off);
    return (n > rem) ? rem : n;
}

void vendor_process(void)
{
    uint8_t cmd = g_vreq[1];
    uint8_t a1 = g_vreq[2], a2 = g_vreq[3], a3 = g_vreq[4], a4 = g_vreq[5], a5 = g_vreq[6];
    uint8_t i, n;
    __xdata uint8_t *r = &s_resp[3];

    for (i = 0u; i < REPORT_VENDOR_TOTAL_LEN; i++) {
        s_resp[i] = 0u;
    }
    s_resp[0] = REPORT_ID_VENDOR;
    s_resp[1] = cmd;
    s_resp[2] = VSTATUS_OK;

    switch (cmd) {
    case VCMD_GET_INFO:
        r[0]  = 'M';
        r[1]  = 'G';
        r[2]  = FW_VER_MAJOR;
        r[3]  = FW_VER_MINOR;
        r[4]  = g_sns_product_id;
        r[5]  = (uint8_t)((g_sns_ok ? INFO_FLAG_SENSOR_OK : 0u) |
                          (g_cfg_dirty ? INFO_FLAG_DIRTY : 0u) |
                          ((g_cfg[CFGO_FLAGS] & CFG_KA_ENABLE) ? INFO_FLAG_KA_ON : 0u) |
                          (g_sniper ? INFO_FLAG_SNIPER : 0u));
        r[6]  = g_btn_raw;
        r[7]  = g_cfg[CFGO_DPI_IDX];
        r[8]  = app_current_cpi();
        r[9]  = g_cfg[CFGO_POLL_DIV];
        r[10] = g_save_gen;
        break;

    case VCMD_GET_CONFIG:
        n = clamp_chunk(a1, CHUNK_MAX);
        r[0] = a1;
        r[1] = n;
        for (i = 0u; i < n; i++) {
            r[(uint8_t)(2u + i)] = g_cfg[(uint8_t)(a1 + i)];
        }
        break;

    case VCMD_SET_CONFIG: {
        uint8_t prev_ka = (uint8_t)(g_cfg[CFGO_FLAGS] & CFG_KA_ENABLE);
        n = clamp_chunk(a1, a2);
        if (n == 0u || n != a2) {
            s_resp[2] = VSTATUS_ERROR;
            break;
        }
        for (i = 0u; i < n; i++) {
            g_cfg[(uint8_t)(a1 + i)] = g_vreq[(uint8_t)(4u + i)];
        }
        config_sanitize();
        g_sniper = 0u;
        app_apply_dpi();
        g_cfg_dirty = 1u;
        if (!prev_ka && (g_cfg[CFGO_FLAGS] & CFG_KA_ENABLE)) {
            led_flash(2u, 2u);
            keepawake_start_demo();
        }
        break;
    }

    case VCMD_SAVE:
        macro_stop();
        config_save();
        led_flash(2u, 2u);
        break;

    case VCMD_DEFAULTS:
        macro_stop();
        config_defaults();
        if (a2) {
            macros_clear();
        }
        config_sanitize();
        app_apply_dpi();
        g_cfg_dirty = 1u;
        if (a1) {
            config_save();
        }
        led_flash(3u, 2u);
        break;

    case VCMD_RELOAD:
        macro_stop();
        config_load();
        app_apply_dpi();
        led_flash(6u, 2u);
        break;

    case VCMD_MACRO_READ:
        if (a1 >= MACRO_SLOTS) {
            s_resp[2] = VSTATUS_ERROR;
            break;
        }
        n = clamp_chunk(a2, CHUNK_MAX);
        r[0] = a1;
        r[1] = a2;
        r[2] = n;
        for (i = 0u; i < n; i++) {
            r[(uint8_t)(3u + i)] = g_macros[a1][(uint8_t)(a2 + i)];
        }
        break;

    case VCMD_MACRO_WRITE:
        n = clamp_chunk(a2, a3);
        if (a1 >= MACRO_SLOTS || n == 0u || n != a3) {
            s_resp[2] = VSTATUS_ERROR;
            break;
        }
        if (macro_slot_active() == a1) {
            macro_stop();
        }
        for (i = 0u; i < n; i++) {
            g_macros[a1][(uint8_t)(a2 + i)] = g_vreq[(uint8_t)(5u + i)];
        }
        if (g_macros[a1][0] > MACRO_MAX_STEPS) {
            g_macros[a1][0] = MACRO_MAX_STEPS;
        }
        g_cfg_dirty = 1u;
        break;

    case VCMD_SENSOR_READ:
        n = (a2 > CHUNK_MAX) ? CHUNK_MAX : a2;
        g_sensor_hold_ms = SENSOR_HOLD_MS;
        r[0] = a1;
        r[1] = n;
        for (i = 0u; i < n; i++) {
            r[(uint8_t)(2u + i)] = sensor_read((uint8_t)((a1 + i) & 0x7Fu));
        }
        break;

    case VCMD_SENSOR_WRITE:
        g_sensor_hold_ms = SENSOR_HOLD_MS;
        if ((a1 & 0x7Fu) == SNS_REG_WRITE_PROT) {
            sensor_write(SNS_REG_WRITE_PROT, a2);
        } else {
            sensor_write_protected((uint8_t)(a1 & 0x7Fu), a2);
        }
        break;

    case VCMD_SENSOR_BURST:
        /* a1 = wreg, a2 = wval, a3 = rreg, a4 = n, a5 = flags (1: do write, 2: raw write) */
        g_sensor_hold_ms = SENSOR_HOLD_MS;
        if (a5 & 1u) {
            if (a5 & 2u) {
                sensor_write((uint8_t)(a1 & 0x7Fu), a2);
            } else {
                sensor_write_protected((uint8_t)(a1 & 0x7Fu), a2);
            }
        }
        n = (a4 > CHUNK_MAX) ? CHUNK_MAX : a4;
        r[0] = a3;
        r[1] = n;
        {
            uint16_t t0 = app_timestamp();
            for (i = 0u; i < n; i++) {
                r[(uint8_t)(2u + i)] = sensor_read((uint8_t)(a3 & 0x7Fu));
            }
            t0 = (uint16_t)(app_timestamp() - t0);
            r[26] = (uint8_t)(t0 & 0xFFu);   /* elapsed for the n reads, 0.5 us units */
            r[27] = (uint8_t)(t0 >> 8);
        }
        break;

    case VCMD_LIVE: {
        uint16_t ms;
        __bit saved_ea = EA;
        EA = 0;
        ms = g_ms;
        EA = saved_ea;
        r[0]  = g_btn_raw;
        r[1]  = g_sns_motion;
        r[2]  = (uint8_t)((uint16_t)g_live_dx & 0xFFu);
        r[3]  = (uint8_t)((uint16_t)g_live_dx >> 8);
        r[4]  = (uint8_t)((uint16_t)g_live_dy & 0xFFu);
        r[5]  = (uint8_t)((uint16_t)g_live_dy >> 8);
        r[6]  = (uint8_t)g_live_wheel;
        r[7]  = (uint8_t)(g_idle_s & 0xFFu);
        r[8]  = (uint8_t)(g_idle_s >> 8);
        r[9]  = g_btn_stable;
        r[10] = (uint8_t)(g_tick_load_max & 0xFFu);   /* worst tick, 0.5 us units */
        r[11] = (uint8_t)(g_tick_load_max >> 8);
        r[12] = (uint8_t)(ms & 0xFFu);                /* free-running ms counter */
        r[13] = (uint8_t)(ms >> 8);
        g_tick_load_max = 0u;
        g_live_dx = 0;
        g_live_dy = 0;
        g_live_wheel = 0;
        break;
    }

    case VCMD_LED_OVERRIDE:
        r[0] = led_override(a1, a2, a3, a4, a5);
        break;

    case VCMD_LED_DIRECT:
        r[0] = led_direct(a1);
        break;

    case VCMD_LED_TEST:
        g_led_test = a1;
        r[0] = a1;
        break;

    case VCMD_SENSOR_TIMING:
        if (a1 && a2) {
            g_sns_srad = a2;
            g_cfg[CFGO_SNS_SRAD] = a2;
            g_cfg_dirty = 1u;
        }
        r[0] = g_sns_srad;
        break;

    case VCMD_PLAY_MACRO:
        macro_start(a1, MACRO_MODE_ONCE, 0xFFu);
        break;

    default:
        s_resp[2] = VSTATUS_ERROR;
        break;
    }

    usb_publish_vendor_response(s_resp);
}
