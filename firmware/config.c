/* SPDX-License-Identifier: GPL-3.0-or-later */
/*
 * Live configuration, defaults, validation and flash persistence.
 *
 * Flash programming uses the IB/SSP interface. Erase/program are restricted to
 * the NVM window 0x6000..0x65FF so a bug can never touch code or the bootloader.
 *
 * Copyright (C) 2026 Mouse GPL Contributors
 */
#include "config.h"
#include "sh68f90x.h"

__xdata uint8_t g_cfg[CFG_SIZE];
__xdata uint8_t g_macros[MACRO_SLOTS][MACRO_SLOT_SIZE];
__data  uint8_t g_cfg_dirty;
__data  uint8_t g_save_gen;

static __data uint8_t s_active_slot; /* 0..7 or 0xFF */

static void ssp_unlock_and_go(uint8_t cmd)
{
    IB_CON1 = cmd;
    IB_CON2 = 0x05u;
    IB_CON3 = 0x0Au;
    IB_CON4 = 0x09u;
    IB_CON5 = 0x06u;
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
}

static void ssp_erase_sector(uint8_t sector)
{
    __bit saved_ea;
    if (sector < FLASH_MACRO_SECTOR || sector > FLASH_JOURNAL_SECTOR1) {
        return;
    }
    wdt_kick();
    saved_ea  = EA;
    EA        = 0;
    FLASHCON  = 0u;
    XPAGE     = (uint8_t)(sector << 1);
    IB_OFFSET = 0u;
    ssp_unlock_and_go(SSP_CMD_ERASE);
    XPAGE     = 0u;
    EA        = saved_ea;
    wdt_kick();
}

static void ssp_write_byte(uint16_t addr, uint8_t val)
{
    __bit saved_ea;
    if (addr < FLASH_MACRO_ADDR || addr >= FLASH_NVM_END) {
        return;
    }
    saved_ea  = EA;
    EA        = 0;
    FLASHCON  = 0u;
    XPAGE     = (uint8_t)(addr >> 8);
    IB_OFFSET = (uint8_t)(addr & 0xFFu);
    IB_DATA   = val;
    ssp_unlock_and_go(SSP_CMD_PROGRAM);
    XPAGE     = 0u;
    EA        = saved_ea;
}

static const __code uint8_t k_default_cfg[CFG_SIZE] = {
    CFG_MAGIC, CFG_VERSION,
    NUM_DPI, 3u,                                  /* 8 DPI stages, start at stage 3 (~798 CPI) */
    0x07u, 0x0Bu, 0x0Eu, 0x15u, 0x20u, 0x2Au, 0x35u, 0x3Fu, /* ~266, 418, 532, 798, 1216, 1596, 2014, 2394 CPI */
    0x01u, 0x03u, 0x02u, 0x06u, 0x04u, 0x05u, 0x03u, 0x07u, /* red, yellow, green, cyan, blue, magenta, yellow, white */
    0x07u,                                        /* sniper ~266 CPI */
    1u,                                           /* 1000 Hz */
    4u,                                           /* 4 ms eager debounce lockout */
    0u,                                           /* flags */
    (uint8_t)(120u & 0xFFu), (uint8_t)(120u >> 8), /* keep-awake: 120 s (2 min) idle */
    10u,                                          /* keep-awake: 10 px nudge */
    160u,                                         /* LED brightness */
    /* buttons: {type, p1, p2} */
    ACT_MOUSE, 0x01u, 0u,       /* 0 P0.5 Left    */
    ACT_MOUSE, 0x02u, 0u,       /* 1 P0.7 Right   */
    ACT_MOUSE, 0x04u, 0u,       /* 2 P4.2 Middle  */
    ACT_MOUSE, 0x08u, 0u,       /* 3 P4.3 Back    */
    ACT_MOUSE, 0x10u, 0u,       /* 4 P7.0 Forward */
    ACT_DPI,   DPI_OP_SHIFT, 0u,/* 5 P6.1 DPI (hold + Fwd/Back; solo click ignored) */
    ACT_LED,   LED_OP_MODE, 0u, /* 6 P7.6 LED mode button (factory: LED mode / hold = off) */
    ACT_LED,   LED_OP_BRIGHT, 0u,/* 7 P7.7 (factory: profile switch) */
    0u,                         /* sensor t_SRAD: default */
    LED_MODE_OFF, 5u,           /* LED effect (all off by default), speed */
    0x00u, 0x80u, 0xFFu,        /* custom colour */
    0u, 0u, 0u, 0u, 0u, 0u
};

void config_defaults(void)
{
    uint8_t i;
    for (i = 0u; i < CFG_SIZE; i++) {
        g_cfg[i] = k_default_cfg[i];
    }
}

void macros_clear(void)
{
    uint16_t i;
    __xdata uint8_t *p = &g_macros[0][0];
    for (i = 0u; i < (uint16_t)(MACRO_SLOTS * MACRO_SLOT_SIZE); i++) {
        p[i] = 0u;
    }
}

void config_sanitize(void)
{
    uint8_t i, v;
    uint16_t ka;
    __xdata uint8_t *a;

    g_cfg[CFGO_MAGIC]   = CFG_MAGIC;
    g_cfg[CFGO_VERSION] = CFG_VERSION;

    v = g_cfg[CFGO_DPI_COUNT];
    if (v < 1u || v > NUM_DPI) {
        v = NUM_DPI;
        g_cfg[CFGO_DPI_COUNT] = v;
    }
    if (g_cfg[CFGO_DPI_IDX] >= v) {
        g_cfg[CFGO_DPI_IDX] = 0u;
    }
    for (i = 0u; i < NUM_DPI; i++) {
        v = g_cfg[(uint8_t)(CFGO_DPI + i)];
        if (v < CPI_REG_MIN || v > CPI_REG_MAX) {
            g_cfg[(uint8_t)(CFGO_DPI + i)] = k_default_cfg[(uint8_t)(CFGO_DPI + i)];
        }
        g_cfg[(uint8_t)(CFGO_DPI_COLOR + i)] &= 0x07u;
    }
    v = g_cfg[CFGO_SNIPER];
    if (v < CPI_REG_MIN || v > CPI_REG_MAX) {
        g_cfg[CFGO_SNIPER] = 0x07u;
    }
    v = g_cfg[CFGO_POLL_DIV];
    if (v != 1u && v != 2u && v != 4u && v != 8u) {
        g_cfg[CFGO_POLL_DIV] = 1u;
    }
    if (g_cfg[CFGO_DEBOUNCE] > 30u) {
        g_cfg[CFGO_DEBOUNCE] = 30u;
    }
    g_cfg[CFGO_FLAGS] &= 0x3Fu;

    ka = (uint16_t)g_cfg[CFGO_KA_INTERVAL] | ((uint16_t)g_cfg[CFGO_KA_INTERVAL + 1u] << 8);
    if (ka < 5u)    { ka = 5u; }
    if (ka > 3600u) { ka = 3600u; }
    g_cfg[CFGO_KA_INTERVAL]      = (uint8_t)(ka & 0xFFu);
    g_cfg[CFGO_KA_INTERVAL + 1u] = (uint8_t)(ka >> 8);

    v = g_cfg[CFGO_KA_DIST];
    if (v < 1u)       { g_cfg[CFGO_KA_DIST] = 1u; }
    else if (v > 50u) { g_cfg[CFGO_KA_DIST] = 50u; }

    if (g_cfg[CFGO_LED_MODE] >= LED_MODES) {
        g_cfg[CFGO_LED_MODE] = LED_MODE_OFF;
    }
    v = g_cfg[CFGO_LED_SPEED];
    if (v < 1u || v > 10u) {
        g_cfg[CFGO_LED_SPEED] = 5u;
    }

    a = &g_cfg[CFGO_BUTTONS];
    for (i = 0u; i < NUM_BUTTONS; i++, a += 3u) {
        uint8_t t = a[0], p1 = a[1], p2 = a[2];
        if (t > ACT_LED || (t == ACT_MACRO && (p1 >= MACRO_SLOTS || p2 > MACRO_MODE_TOGGLE))) {
            a[0] = ACT_NONE;
        } else if (t == ACT_LED && (p1 > LED_OP_SET_MODE || p2 >= LED_MODES)) {
            a[1] = LED_OP_MODE;
            a[2] = 0u;
        } else if (t == ACT_DPI && p1 > DPI_OP_SHIFT) {
            a[1] = DPI_OP_SHIFT;
        }
    }
    a = &g_macros[0][0];
    for (i = 0u; i < MACRO_SLOTS; i++, a += MACRO_SLOT_SIZE) {
        if (*a > MACRO_MAX_STEPS) {
            *a = 0u;
        }
    }
}

static uint8_t rec_checksum(const __code uint8_t *p)
{
    uint8_t i, acc = 0x5Au;
    for (i = 4u; i < (uint8_t)(4u + CFG_SIZE); i++) {
        acc = (uint8_t)(((uint8_t)(acc << 1) | (acc >> 7)) ^ p[i]);
    }
    return acc;
}

static uint8_t ram_checksum(void)
{
    uint8_t i, acc = 0x5Au;
    for (i = 0u; i < CFG_SIZE; i++) {
        acc = (uint8_t)(((uint8_t)(acc << 1) | (acc >> 7)) ^ g_cfg[i]);
    }
    return acc;
}

static const __code uint8_t *slot_ptr(uint8_t s)
{
    return (const __code uint8_t *)(FLASH_JOURNAL_ADDR + (uint16_t)s * FLASH_JOURNAL_SLOT);
}

static uint8_t slot_valid(uint8_t s)
{
    const __code uint8_t *p = slot_ptr(s);
    if (p[0] != 0xA5u || p[1] != 0x5Au || p[4] != CFG_MAGIC || p[5] != CFG_VERSION) {
        return 0u;
    }
    return (rec_checksum(p) == p[3]) ? 1u : 0u;
}

static uint8_t slot_erased(uint8_t s)
{
    const __code uint8_t *p = slot_ptr(s);
    uint8_t i;
    for (i = 0u; i < (uint8_t)(4u + CFG_SIZE); i++) {
        if (p[i] != 0u) {
            return 0u;
        }
    }
    return 1u;
}

void config_load(void)
{
    uint8_t s;
    uint16_t j;
    const __code uint8_t *p;
    __xdata uint8_t *m;

    config_defaults();
    s_active_slot = 0xFFu;
    g_save_gen    = 0u;
    for (s = 0u; s < FLASH_JOURNAL_SLOTS; s++) {
        wdt_kick();
        if (slot_valid(s)) {
            s_active_slot = s; /* slots are written in order, the last valid one is newest */
        }
    }
    if (s_active_slot != 0xFFu) {
        p = slot_ptr(s_active_slot);
        g_save_gen = p[2];
        for (s = 0u; s < CFG_SIZE; s++) {
            g_cfg[s] = p[(uint8_t)(4u + s)];
        }
    }

    p = (const __code uint8_t *)FLASH_MACRO_ADDR;
    m = &g_macros[0][0];
    for (j = 0u; j < (uint16_t)(MACRO_SLOTS * MACRO_SLOT_SIZE); j++) {
        m[j] = p[j];
    }
    config_sanitize();
    g_cfg_dirty = 0u;
}

static void save_macros_if_changed(void)
{
    const __code uint8_t *p = (const __code uint8_t *)FLASH_MACRO_ADDR;
    const __xdata uint8_t *m = &g_macros[0][0];
    uint16_t j;

    for (j = 0u; j < (uint16_t)(MACRO_SLOTS * MACRO_SLOT_SIZE); j++) {
        if (p[j] != m[j]) {
            ssp_erase_sector(FLASH_MACRO_SECTOR);
            for (j = 0u; j < (uint16_t)(MACRO_SLOTS * MACRO_SLOT_SIZE); j++) {
                if ((j & 0x3Fu) == 0u) {
                    wdt_kick();
                }
                ssp_write_byte((uint16_t)(FLASH_MACRO_ADDR + j), m[j]);
            }
            return;
        }
    }
}

void config_save(void)
{
    uint8_t target, i, same = 0u;
    uint16_t a;
    const __code uint8_t *p;

    config_sanitize();
    save_macros_if_changed();

    if (s_active_slot != 0xFFu) {
        p = slot_ptr(s_active_slot);
        same = 1u;
        for (i = 0u; i < CFG_SIZE; i++) {
            if (p[(uint8_t)(4u + i)] != g_cfg[i]) {
                same = 0u;
                break;
            }
        }
    }
    if (!same) {
        target = (s_active_slot == 0xFFu) ? 0u : (uint8_t)(s_active_slot + 1u);
        if (target >= FLASH_JOURNAL_SLOTS || !slot_erased(target)) {
            ssp_erase_sector(FLASH_JOURNAL_SECTOR0);
            ssp_erase_sector(FLASH_JOURNAL_SECTOR1);
            target = 0u;
        }
        wdt_kick();
        g_save_gen = (uint8_t)(g_save_gen + 1u);
        a = (uint16_t)(FLASH_JOURNAL_ADDR + (uint16_t)target * FLASH_JOURNAL_SLOT);
        /* payload first, header last: a power cut mid-write leaves an invalid slot */
        for (i = 0u; i < CFG_SIZE; i++) {
            ssp_write_byte((uint16_t)(a + 4u + i), g_cfg[i]);
        }
        ssp_write_byte((uint16_t)(a + 2u), g_save_gen);
        ssp_write_byte((uint16_t)(a + 3u), ram_checksum());
        ssp_write_byte((uint16_t)(a + 1u), 0x5Au);
        ssp_write_byte(a, 0xA5u);
        s_active_slot = target;
    }
    g_cfg_dirty = 0u;
}
