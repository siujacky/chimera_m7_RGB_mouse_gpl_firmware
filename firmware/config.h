/* SPDX-License-Identifier: GPL-3.0-or-later */
/*
 * Live configuration, defaults, validation and flash persistence.
 *
 * Copyright (C) 2026 Mouse GPL Contributors
 */
#ifndef MOUSE_CONFIG_H
#define MOUSE_CONFIG_H

#include <stdint.h>
#include "protocol.h"

/* Flash layout (512-byte erase sectors; erased state reads 0x00 on this MCU family) */
#define CODE_LIMIT            0x6000u
#define FLASH_MACRO_ADDR      0x6000u /* 0x6000..0x61FF : 8 x 64 B macros      */
#define FLASH_MACRO_SECTOR    0x30u
#define FLASH_JOURNAL_ADDR    0x6200u /* 0x6200..0x65FF : 8 x 128 B config log */
#define FLASH_JOURNAL_SECTOR0 0x31u
#define FLASH_JOURNAL_SECTOR1 0x32u
#define FLASH_JOURNAL_SLOTS   8u
#define FLASH_JOURNAL_SLOT    128u
#define FLASH_NVM_END         0x6600u

extern __xdata uint8_t g_cfg[CFG_SIZE];
extern __xdata uint8_t g_macros[MACRO_SLOTS][MACRO_SLOT_SIZE];
extern __data  uint8_t g_cfg_dirty;
extern __data  uint8_t g_save_gen;

#define CFG_ACTION(i) (&g_cfg[CFGO_BUTTONS + (uint8_t)((i) * 3u)])

void    config_defaults(void);
void    macros_clear(void);
void    config_sanitize(void);
void    config_load(void);     /* from flash, or defaults */
void    config_save(void);     /* journal + macros (only if changed) */

#endif /* MOUSE_CONFIG_H */
