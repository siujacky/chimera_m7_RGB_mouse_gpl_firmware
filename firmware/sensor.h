/* SPDX-License-Identifier: GPL-3.0-or-later */
/*
 * PixArt PAW3212-class optical sensor driver (3-wire serial: NCS, SCLK, SDIO).
 *
 * Copyright (C) 2026 Mouse GPL Contributors
 */
#ifndef MOUSE_SENSOR_H
#define MOUSE_SENSOR_H

#include <stdint.h>

#define SNS_REG_PRODUCT_ID1 0x00u /* 0x30 on PAW3212 */
#define SNS_REG_PRODUCT_ID2 0x01u
#define SNS_REG_MOTION      0x02u /* bit 7 = motion since last read */
#define SNS_REG_DX_LO       0x03u
#define SNS_REG_DY_LO       0x04u
#define SNS_REG_OP_MODE     0x05u
#define SNS_REG_CONFIG      0x06u
#define SNS_REG_WRITE_PROT  0x09u /* 0x5A = unlock, 0x00 = lock */
#define SNS_REG_CPI_X       0x0Du
#define SNS_REG_CPI_Y       0x0Eu
#define SNS_REG_DXY_HI      0x12u /* [7:4] = dX[11:8], [3:0] = dY[11:8] */

#define SNS_PRODUCT_ID_EXPECTED 0x30u

extern __xdata uint8_t g_sns_product_id;
extern __xdata uint8_t g_sns_ok;
extern __xdata uint8_t g_sns_motion;
extern __xdata uint8_t g_sns_srad;
#define SNS_SRAD_DEFAULT 10u /* ~11 us. Measured on this mouse: 0 errors in 7680 reads at every value 1..50
                              (factory timing was 50 = ~45 us). Tunable via VCMD_SENSOR_TIMING. */

uint8_t sensor_read(uint8_t reg);
void    sensor_write(uint8_t reg, uint8_t val);
/* Write with the write-protect register opened and closed around it */
void    sensor_write_protected(uint8_t reg, uint8_t val);

void    sensor_init(uint8_t cpi_reg);
void    sensor_set_cpi(uint8_t cpi_reg);
/* Reads motion; returns 1 and fills *dx, *dy (12-bit sign extended) if the sensor moved */
uint8_t sensor_read_motion(__xdata int16_t *dx, __xdata int16_t *dy);

#endif /* MOUSE_SENSOR_H */
