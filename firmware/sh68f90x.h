/* SPDX-License-Identifier: GPL-3.0-or-later */
/*
 * Sino Wealth SH68F90x-family (SH68F903A-compatible SFR map) definitions,
 * used by the open-source firmware for the SINO WEALTH Wired Gaming Mouse (3402:0200).
 * Derived from the Chimera KM7 GPL firmware header.
 *
 * Copyright (C) 2026 Chimera KM7 GPL Contributors
 * Copyright (C) 2026 Mouse GPL Contributors
 *
 * This program is free software: you can redistribute it and/or modify
 * it under the terms of the GNU General Public License as published by
 * the Free Software Foundation, either version 3 of the License, or
 * (at your option) any later version.
 */

#ifndef SH68F90X_H
#define SH68F90X_H

#include <stdint.h>

/* Core 8051 & CPU SFRs */
__sfr __at(0x81) SP;
__sfr __at(0x82) DPL;
__sfr __at(0x83) DPH;
__sfr __at(0x84) DPL1;
__sfr __at(0x85) DPH1;
__sfr __at(0x86) INSCON;
__sfr __at(0x87) PCON;
__sfr __at(0xD0) PSW;
__sfr __at(0xE0) ACC;
__sfr __at(0xF0) B;
__sfr __at(0xF1) AUXC;

/* Power, Regulator, Watchdog, Clock & PLL */
__sfr __at(0x8E) SUSLO;
__sfr __at(0x8F) REGCON;
__sfr __at(0xB1) RSTSTAT;
__sfr __at(0xB2) CLKCON;
__sfr __at(0xBC) PLLCON;
__sfr __at(0xBD) CLKLO;

#define REGCON_REGEN   (1u << 0)
#define CLKCON_FS      (1u << 2)
#define CLKCON_HFON    (1u << 3)
#define PLLCON_PLLFS   (1u << 0)
#define PLLCON_PLLON   (1u << 1)
#define PLLCON_PLLSTA  (1u << 2)

/* Flash Self-Programming (SSP) */
__sfr __at(0xA7) FLASHCON;
__sfr __at(0xF2) IB_CON1;
__sfr __at(0xF3) IB_CON2;
__sfr __at(0xF4) IB_CON3;
__sfr __at(0xF5) IB_CON4;
__sfr __at(0xF6) IB_CON5;
__sfr __at(0xF7) XPAGE;
__sfr __at(0xFB) IB_OFFSET;
__sfr __at(0xFC) IB_DATA;

#define SSP_CMD_PROGRAM 0x6Eu
#define SSP_CMD_ERASE   0xE6u

/* Interrupt Control */
__sfr __at(0xA8) IEN0;
__sfr __at(0xA9) IEN1;
__sfr __at(0xB4) IPH0;
__sfr __at(0xB5) IPH1;
__sfr __at(0xB6) EXF0;
__sfr __at(0xB8) IPL0;
__sfr __at(0xB9) IPL1;
__sfr __at(0xBA) IENC;
__sfr __at(0xE8) EXF1;

__sbit __at(0xAF) EA;   /* IEN0.7 */
__sbit __at(0xA8) ET2;  /* IEN0.0 */

#define IEN1_EUSB      (1u << 0)

#define INT_VEC_TIMER2 0
#define INT_VEC_USB    7

/* Timer 2 (System Tick) */
__sfr __at(0xC8) T2CON;
__sfr __at(0xC9) T2MOD;
__sfr __at(0xCA) RCAP2L;
__sfr __at(0xCB) RCAP2H;
__sfr __at(0xCC) TL2;
__sfr __at(0xCD) TH2;

__sbit __at(0xCF) TF2;  /* T2CON.7 */
__sbit __at(0xCA) TR2;  /* T2CON.2 */

/* EUART (disabled in keyboard mode) */
__sfr __at(0xD8) SCON;
__sfr __at(0xAB) SADDR;
__sfr __at(0xAC) SADEN;
__sfr __at(0xAD) SBRTH;
__sfr __at(0xAE) SBRTL;
__sfr __at(0xAF) SFINE;

/* GPIO Data, Direction (1=Output, 0=Input), Pull-Up (1=Enabled), & Drive */
__sfr __at(0x80) P0;
__sfr __at(0x90) P1;
__sfr __at(0x98) P2;
__sfr __at(0xA0) P3;
__sfr __at(0xB0) P4;
__sfr __at(0x88) P5;
__sfr __at(0xC0) P6;
__sfr __at(0xF8) P7;

__sfr __at(0xE1) P0CR;
__sfr __at(0xE2) P1CR;
__sfr __at(0xE3) P2CR;
__sfr __at(0xE4) P3CR;
__sfr __at(0xE5) P4CR;
__sfr __at(0xE6) P5CR;
__sfr __at(0xE7) P6CR;
__sfr __at(0xD1) P7CR;

__sfr __at(0xE9) P0PCR;
__sfr __at(0xEA) P1PCR;
__sfr __at(0xEB) P2PCR;
__sfr __at(0xEC) P3PCR;
__sfr __at(0xED) P4PCR;
__sfr __at(0xEE) P5PCR;
__sfr __at(0xEF) P6PCR;
__sfr __at(0xD9) P7PCR;

__sfr __at(0x8C) DRVCON;
__sfr __at(0xA5) P1DRV;
__sfr __at(0xA6) P2DRV;
__sfr __at(0xBB) P3DRV;
__sfr __at(0x8D) P5DRV;

/* GPIO Bit Definitions Used on the mouse PCB (see analysis/HARDWARE.md) */
/* Buttons, active low with pull-ups */
__sbit __at(0x85) PIN_BTN0;  /* P0.5  Left    */
__sbit __at(0x87) PIN_BTN1;  /* P0.7  Right   */
__sbit __at(0xB2) PIN_BTN2;  /* P4.2  Middle  */
__sbit __at(0xB3) PIN_BTN3;  /* P4.3  Back    */
__sbit __at(0xF8) PIN_BTN4;  /* P7.0  Forward */
__sbit __at(0xC1) PIN_BTN5;  /* P6.1  DPI     */
__sbit __at(0xFE) PIN_BTN6;  /* P7.6  (unpopulated?) */
__sbit __at(0xFF) PIN_BTN7;  /* P7.7  (unpopulated?) */
/* Wheel quadrature encoder */
__sbit __at(0x8B) PIN_WHEEL_A; /* P5.3 */
__sbit __at(0x8C) PIN_WHEEL_B; /* P5.4 */
/* PixArt PAW3212-class sensor, 3-wire serial */
__sbit __at(0xC0) PIN_SNS_NCS;  /* P6.0 */
__sbit __at(0xFB) PIN_SNS_SCLK; /* P7.3 */
__sbit __at(0xF9) PIN_SNS_SDIO; /* P7.1 */
/* RGB LED, active low */
#define LED_MASK_R 0x08u /* P6.3 */
#define LED_MASK_G 0x10u /* P6.4 */
#define LED_MASK_B 0x20u /* P6.5 */
#define LED_MASK_ALL 0x38u



/* USB Hardware SIE SFRs */
__sfr __at(0x91) USBCON;
__sfr __at(0x92) USBIF1;
__sfr __at(0x93) USBIF2;
__sfr __at(0x94) USBIE1;
__sfr __at(0x95) USBIE2;
__sfr __at(0x96) USBADDR;
__sfr __at(0x97) EP0CON;
__sfr __at(0x99) EP1CON;
__sfr __at(0x9A) EP2CON;
__sfr __at(0x9B) IEP0CNT;
__sfr __at(0x9C) IEP1CNT;
__sfr __at(0x9D) IEP2CNT;
__sfr __at(0x9E) OEP0CNT;
__sfr __at(0x9F) OEP1CNT;
__sfr __at(0xA4) OEP2CNT;

/* USBCON bits */
#define USBCON_GOSUSP   (1u << 0)
#define USBCON_WKUP     (1u << 1)
#define USBCON_SWRST    (1u << 5)
#define USBCON_SW1CON   (1u << 6)
#define USBCON_ENUSB    (1u << 7)

/* USBIF1 / USBIE1 bits */
#define USBIF1_USBRST   (1u << 0)
#define USBIF1_SUSP     (1u << 1)
#define USBIF1_RESM     (1u << 2)
#define USBIF1_SOF      (1u << 3)
#define USBIF1_SETUP    (1u << 4)
#define USBIF1_OW       (1u << 5)
#define USBIF1_OVER     (1u << 6)
#define USBIF1_PUP      (1u << 7)

/* USBIF2 / USBIE2 bits */
#define USBIF2_IEP0     (1u << 0)
#define USBIF2_IEP1     (1u << 1)
#define USBIF2_IEP2     (1u << 2)
#define USBIF2_OEP0     (1u << 4)
#define USBIF2_OEP1     (1u << 5)
#define USBIF2_OEP2     (1u << 6)

/* EPxCON bits */
#define EPCON_OEPRDY    (1u << 0)
#define EPCON_OEPSTL    (1u << 1)
#define EPCON_IEPRDY    (1u << 2)
#define EPCON_IEPSTL    (1u << 3)
#define EPCON_OEPDTG    (1u << 6)
#define EPCON_IEPDTG    (1u << 7)

/* USB Endpoint Hardware XRAM Buffers (verified @ 0x1100..0x11BF) */
#define EP0_BUF_SIZE    8u
#define EP1_BUF_SIZE    16u
#define EP2_BUF_SIZE    64u

static __xdata __at(0x1100) volatile uint8_t EP0_OUT_BUF[EP0_BUF_SIZE];
static __xdata __at(0x1108) volatile uint8_t EP0_IN_BUF[EP0_BUF_SIZE];
static __xdata __at(0x1110) volatile uint8_t EP1_OUT_BUF[EP1_BUF_SIZE];
static __xdata __at(0x1120) volatile uint8_t EP1_IN_BUF[EP1_BUF_SIZE];
static __xdata __at(0x1140) volatile uint8_t EP2_OUT_BUF[EP2_BUF_SIZE];
static __xdata __at(0x1180) volatile uint8_t EP2_IN_BUF[EP2_BUF_SIZE];

/* SH68F903A ISP Bootloader Entry Point (verified from 0x7000..0x7FFF dump) */
#define SH68F90X_FLASH_SIZE      0x8000u
#define SH68F90X_FIRMWARE_SIZE   0x7000u
#define SH68F90X_ISP_BASE        0x7000u
#define SH68F90X_ISP_ENTRY       0x7B00u
#define SH68F90X_ISP_KEY_A       0x5Au
#define SH68F90X_ISP_KEY_B       0xA5u

#define wdt_kick() do { RSTSTAT = 0x00u; } while (0)

#endif /* SH68F90X_H */
