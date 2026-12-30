/* SPDX-License-Identifier: GPL-3.0-or-later */
/*
 * PixArt PAW3212-class optical sensor driver.
 *
 * Electrical behaviour (from the board): NCS (P6.0), SCLK (P7.3) and SDIO (P7.1)
 * are driven open-drain style: a line is pulled low by switching the pin to output
 * with latch 0, and released high by switching it back to input with latch 1.
 *
 * Serial protocol (PixArt 3-wire): MSB first, the host changes SDIO while SCLK is low
 * and the sensor samples on the rising edge. A write sends addr | 0x80 then data.
 * A read sends addr, waits t_SRAD, then clocks 8 bits in, sampled after each rising edge.
 *
 * Only called from the main loop (never from an interrupt).
 *
 * Copyright (C) 2026 Mouse GPL Contributors
 */
#include "sensor.h"
#include "sh68f90x.h"

__xdata uint8_t g_sns_product_id;
__xdata uint8_t g_sns_ok;
__xdata uint8_t g_sns_motion;
__xdata uint8_t g_sns_srad; /* set from config before sensor_init();  t_SRAD in sns_delay units (~1.4 us each on this chip) */

#define P7_SCLK 0x08u
#define P7_SDIO 0x02u
#define P6_NCS  0x01u

/* ~0.7 us per unit at 24 MHz (same loop shape as a 16-cycle spin) */
static void sns_delay(uint8_t units)
{
    while (units--) {
        __asm
            nop
            nop
            nop
            nop
            nop
            nop
            nop
            nop
        __endasm;
    }
}

#define SCLK_LOW()   do { PIN_SNS_SCLK = 0; P7CR |= P7_SCLK; PIN_SNS_SCLK = 0; } while (0)
#define SCLK_HIGH()  do { P7CR &= (uint8_t)~P7_SCLK; PIN_SNS_SCLK = 1; } while (0)
#define SDIO_LOW()   do { PIN_SNS_SDIO = 0; P7CR |= P7_SDIO; PIN_SNS_SDIO = 0; } while (0)
#define SDIO_REL()   do { P7CR &= (uint8_t)~P7_SDIO; PIN_SNS_SDIO = 1; } while (0)
#define NCS_LOW()    do { PIN_SNS_NCS = 0; P6CR |= P6_NCS; PIN_SNS_NCS = 0; } while (0)
#define NCS_HIGH()   do { P6CR &= (uint8_t)~P6_NCS; PIN_SNS_NCS = 1; } while (0)

/* ~0.25 us of padding at 24 MHz; keeps each SCLK phase >= ~0.5 us like the board firmware */
#define NOP4() do { __asm__("nop"); __asm__("nop"); __asm__("nop"); __asm__("nop"); } while (0)

static void sns_tx_byte(uint8_t b)
{
    uint8_t i;
    for (i = 0u; i < 8u; i++) {
        SCLK_LOW();
        if (b & 0x80u) {
            SDIO_REL();
        } else {
            SDIO_LOW();
        }
        b = (uint8_t)(b << 1);
        NOP4();
        SCLK_HIGH();            /* sensor samples SDIO on this rising edge */
        NOP4();
        NOP4();
    }
}

static uint8_t sns_rx_byte(void)
{
    uint8_t i, b = 0u;
    SDIO_REL();
    for (i = 0u; i < 8u; i++) {
        SCLK_LOW();             /* sensor drives the next bit after this falling edge */
        NOP4();
        NOP4();
        SCLK_HIGH();
        NOP4();
        b = (uint8_t)(b << 1);
        if (PIN_SNS_SDIO) {
            b |= 1u;
        }
    }
    return b;
}

uint8_t sensor_read(uint8_t reg)
{
    uint8_t v;
    NCS_LOW();
    SCLK_HIGH();
    sns_tx_byte((uint8_t)(reg & 0x7Fu));
    SDIO_REL();
    sns_delay(g_sns_srad);     /* t_SRAD (address-to-data delay) */
    v = sns_rx_byte();
    NCS_HIGH();
    sns_delay(2u);
    return v;
}

void sensor_write(uint8_t reg, uint8_t val)
{
    NCS_LOW();
    SCLK_HIGH();
    sns_tx_byte((uint8_t)(reg | 0x80u));
    sns_tx_byte(val);
    sns_delay(1u);
    NCS_HIGH();
    SDIO_REL();
    sns_delay(50u);            /* t_SWW / t_SWR */
}

void sensor_write_protected(uint8_t reg, uint8_t val)
{
    sensor_write(SNS_REG_WRITE_PROT, 0x5Au);
    sensor_write(reg, val);
    sensor_write(SNS_REG_WRITE_PROT, 0x00u);
}

void sensor_set_cpi(uint8_t cpi_reg)
{
    if (cpi_reg < 1u)    { cpi_reg = 1u; }
    if (cpi_reg > 0x3Fu) { cpi_reg = 0x3Fu; }
    sensor_write(SNS_REG_WRITE_PROT, 0x5Au);
    sensor_write(SNS_REG_CPI_X, cpi_reg);
    sensor_write(SNS_REG_CPI_Y, cpi_reg);
    sensor_write(SNS_REG_WRITE_PROT, 0x00u);
}

void sensor_init(uint8_t cpi_reg)
{
    uint8_t tries;

    NCS_HIGH();
    SCLK_HIGH();
    SDIO_REL();
    /* Resync the serial port: toggle NCS, as recommended for PixArt serial sensors */
    sns_delay(200u);
    NCS_LOW();
    sns_delay(10u);
    NCS_HIGH();
    sns_delay(200u);

    g_sns_ok = 0u;
    for (tries = 0u; tries < 5u; tries++) {
        wdt_kick();
        g_sns_product_id = sensor_read(SNS_REG_PRODUCT_ID1);
        if (g_sns_product_id == SNS_PRODUCT_ID_EXPECTED) {
            g_sns_ok = 1u;
            break;
        }
        sns_delay(250u);
    }

    sensor_write(SNS_REG_WRITE_PROT, 0x5Au);
    sensor_write(SNS_REG_CONFIG, 0x11u);  /* same configuration value the board ships with */
    sensor_write(0x19u, 0x0Cu);          /* board-specific tuning value seen on this mouse */
    sensor_write(SNS_REG_CPI_X, cpi_reg);
    sensor_write(SNS_REG_CPI_Y, cpi_reg);
    sensor_write(SNS_REG_WRITE_PROT, 0x00u);

    /* Drain any motion accumulated during power-up */
    (void)sensor_read(SNS_REG_MOTION);
    (void)sensor_read(SNS_REG_DX_LO);
    (void)sensor_read(SNS_REG_DY_LO);
    (void)sensor_read(SNS_REG_DXY_HI);
}

uint8_t sensor_read_motion(__xdata int16_t *dx, __xdata int16_t *dy)
{
    uint8_t lx, ly, hi;
    uint16_t x, y;

    g_sns_motion = sensor_read(SNS_REG_MOTION);
    if (!(g_sns_motion & 0x80u)) {
        return 0u;
    }
    lx = sensor_read(SNS_REG_DX_LO);
    ly = sensor_read(SNS_REG_DY_LO);
    hi = sensor_read(SNS_REG_DXY_HI);

    x = (uint16_t)(((uint16_t)(hi & 0xF0u) << 4) | lx);
    y = (uint16_t)(((uint16_t)(hi & 0x0Fu) << 8) | ly);
    if (x & 0x0800u) { x |= 0xF000u; }
    if (y & 0x0800u) { y |= 0xF000u; }
    *dx = (int16_t)x;
    *dy = (int16_t)y;
    return 1u;
}
