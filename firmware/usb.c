/* SPDX-License-Identifier: GPL-3.0-or-later */
/*
 * USB composite HID stack for the Mouse GPL firmware.
 * EP0 control state machine derived from the Chimera KM7 GPL firmware.
 *
 * Interface 0 (EP1 IN 0x81, 1 ms): boot-capable mouse
 *   report: buttons(5 bits), X int16, Y int16, wheel int8, AC pan int8  (7 bytes, no ID)
 * Interface 1 (EP2 IN 0x82, 1 ms):
 *   ID 1: keyboard (mods, reserved, 6 keys)   ID 2: consumer control (16-bit usage)
 *   ID 5: 5-byte feature (0x75 = enter ISP)   ID 8: 32-byte vendor feature (protocol.h)
 *
 * Copyright (C) 2026 Chimera KM7 GPL Contributors
 * Copyright (C) 2026 Mouse GPL Contributors
 */
#include "usb.h"
#include "sh68f90x.h"
#include "app.h"

volatile __data uint8_t g_usb_configured;
volatile __data uint8_t g_usb_boot_protocol;
volatile __data uint8_t g_usb_isp_requested;
volatile __data uint8_t g_usb_suspended;
volatile __data uint8_t g_usb_reset_seen;

volatile __xdata uint8_t g_vreq_pending;
__xdata uint8_t g_vreq[REPORT_VENDOR_TOTAL_LEN];
__xdata uint8_t g_vresp[REPORT_VENDOR_TOTAL_LEN]; /* last published vendor response */

#define MOUSE_REPORT_LEN 7u

/* Disable 1 kHz SOF interrupts during active use; enable SOF only while suspended to catch resume */
#define USBIE1_ACTIVE (uint8_t)(USBIF1_USBRST | USBIF1_SUSP | USBIF1_RESM | USBIF1_SETUP | USBIF1_OVER)
#define USBIE1_SUSP   (uint8_t)(USBIF1_USBRST | USBIF1_RESM | USBIF1_SOF | USBIF1_SETUP | USBIF1_OVER)

static const __code uint8_t k_hid_desc_if0[] = {
    0x05u, 0x01u, 0x09u, 0x02u, 0xA1u, 0x01u,       /* Usage Page GD, Mouse, Collection App */
    0x09u, 0x01u, 0xA1u, 0x00u,                     /*   Pointer, Collection Physical      */
    0x05u, 0x09u, 0x19u, 0x01u, 0x29u, 0x05u,       /*   Buttons 1..5                      */
    0x15u, 0x00u, 0x25u, 0x01u, 0x75u, 0x01u, 0x95u, 0x05u, 0x81u, 0x02u,
    0x75u, 0x03u, 0x95u, 0x01u, 0x81u, 0x01u,       /*   3 bit padding                     */
    0x05u, 0x01u, 0x09u, 0x30u, 0x09u, 0x31u,       /*   X, Y int16                        */
    0x16u, 0x01u, 0x80u, 0x26u, 0xFFu, 0x7Fu, 0x75u, 0x10u, 0x95u, 0x02u, 0x81u, 0x06u,
    0x09u, 0x38u,                                   /*   Wheel int8                        */
    0x15u, 0x81u, 0x25u, 0x7Fu, 0x75u, 0x08u, 0x95u, 0x01u, 0x81u, 0x06u,
    0x05u, 0x0Cu, 0x0Au, 0x38u, 0x02u,              /*   AC Pan int8                       */
    0x95u, 0x01u, 0x81u, 0x06u,
    0xC0u, 0xC0u
};

static const __code uint8_t k_hid_desc_if1[] = {
    /* ID 1: keyboard */
    0x05u, 0x01u, 0x09u, 0x06u, 0xA1u, 0x01u, 0x85u, REPORT_ID_KEYBOARD,
    0x05u, 0x07u, 0x19u, 0xE0u, 0x29u, 0xE7u, 0x15u, 0x00u, 0x25u, 0x01u,
    0x75u, 0x01u, 0x95u, 0x08u, 0x81u, 0x02u,
    0x75u, 0x08u, 0x95u, 0x01u, 0x81u, 0x01u,
    0x15u, 0x00u, 0x26u, 0xFFu, 0x00u, 0x19u, 0x00u, 0x2Au, 0xFFu, 0x00u,
    0x75u, 0x08u, 0x95u, 0x06u, 0x81u, 0x00u,
    0xC0u,
    /* ID 2: consumer control */
    0x05u, 0x0Cu, 0x09u, 0x01u, 0xA1u, 0x01u, 0x85u, REPORT_ID_CONSUMER,
    0x19u, 0x00u, 0x2Au, 0xFFu, 0x03u, 0x15u, 0x00u, 0x26u, 0xFFu, 0x03u,
    0x75u, 0x10u, 0x95u, 0x01u, 0x81u, 0x00u,
    0xC0u,
    /* ID 5: ISP feature (5 bytes) */
    0x06u, 0x00u, 0xFFu, 0x09u, 0x01u, 0xA1u, 0x01u, 0x85u, REPORT_ID_ISP,
    0x15u, 0x00u, 0x26u, 0xFFu, 0x00u, 0x09u, 0x00u,
    0x75u, 0x08u, 0x95u, 0x05u, 0xB1u, 0x02u, 0xC0u,
    /* ID 8: vendor feature (32 bytes) */
    0x06u, 0x00u, 0xFFu, 0x09u, 0x01u, 0xA1u, 0x01u, 0x85u, REPORT_ID_VENDOR,
    0x15u, 0x00u, 0x26u, 0xFFu, 0x00u, 0x09u, 0x00u,
    0x75u, 0x08u, 0x95u, 0x20u, 0xB1u, 0x02u, 0xC0u
};

static const __code uint8_t k_dev_desc[18] = {
    18u, 0x01u,
    0x10u, 0x01u,             /* USB 1.10 */
    0x00u, 0x00u, 0x00u,
    8u,
    (uint8_t)(MOUSE_VID & 0xFFu), (uint8_t)(MOUSE_VID >> 8),
    (uint8_t)(MOUSE_PID & 0xFFu), (uint8_t)(MOUSE_PID >> 8),
    FW_VER_MINOR, (uint8_t)(0x10u | FW_VER_MAJOR), /* bcdDevice 1x.yy marks the GPL firmware */
    1u, 2u, 3u,
    1u
};

#define CFG_DESC_LEN 59u
static const __code uint8_t k_cfg_desc[CFG_DESC_LEN] = {
    9u, 0x02u, CFG_DESC_LEN, 0u, 2u, 1u, 0u, 0xA0u, 50u,       /* 100 mA, remote wakeup */
    9u, 0x04u, 0u, 0u, 1u, 0x03u, 0x01u, 0x02u, 0u,            /* IF0: HID boot mouse */
    9u, 0x21u, 0x11u, 0x01u, 0u, 1u, 0x22u, sizeof(k_hid_desc_if0), 0u,
    7u, 0x05u, 0x81u, 0x03u, 8u, 0u, 1u,
    9u, 0x04u, 1u, 0u, 1u, 0x03u, 0x00u, 0x00u, 0u,            /* IF1: HID */
    9u, 0x21u, 0x11u, 0x01u, 0u, 1u, 0x22u,
    (uint8_t)(sizeof(k_hid_desc_if1) & 0xFFu), (uint8_t)(sizeof(k_hid_desc_if1) >> 8),
    7u, 0x05u, 0x82u, 0x03u, 16u, 0u, 1u
};

static const __code uint8_t k_str0[] = { 4u, 0x03u, 0x09u, 0x04u };
static const __code uint8_t k_str1[] = {
    18u, 0x03u, 'M',0,'o',0,'u',0,'s',0,'e',0,'G',0,'P',0,'L',0
};
static const __code uint8_t k_str2[] = {
    46u, 0x03u, 'W',0,'i',0,'r',0,'e',0,'d',0,' ',0,'G',0,'a',0,'m',0,'i',0,'n',0,'g',0,' ',0,
    'M',0,'o',0,'u',0,'s',0,'e',0,' ',0,'G',0,'P',0,'L',0
};
static const __code uint8_t k_str3[] = {
    22u, 0x03u, 'G',0,'P',0,'L',0,'v',0,'3',0,'-',0,'M',0,'G',0,'1',0,'0',0
};

/* ---- EP0 control state machine ---- */
#define EP0_IDLE        0u
#define EP0_DATA_IN     1u
#define EP0_STATUS_OUT  2u
#define EP0_DATA_OUT    3u
#define EP0_STATUS_IN   4u

#define OUT_TARGET_NONE   0u
#define OUT_TARGET_LED    1u
#define OUT_TARGET_ISP05  2u
#define OUT_TARGET_VEND08 3u

static __data uint8_t  s_ep0_stage;
static __data uint8_t  s_pending_addr;
static __data uint8_t  s_idle_rate;
static __data uint8_t  s_wlen;

static const __code uint8_t * __data s_in_code_ptr;
static __data uint8_t  s_in_xdata_off;
static __data uint8_t  s_in_left;

static __data uint8_t  s_out_target;
static __data uint8_t  s_out_expected;
static __data uint8_t  s_out_got;

static __bit s_addr_pending;
static __bit s_isp_after_ack;
static __bit s_in_from_xdata;
static __bit s_in_exact_wlen;
static __bit s_in_done;
static __bit s_remote_wakeup;

static __xdata uint8_t s_ep0_rx_buf[36];
static __xdata uint8_t s_ep0_tx_buf[36];

static void ep0_stall(void)
{
    s_ep0_stage = EP0_IDLE;
    EP0CON |= (uint8_t)(EPCON_IEPSTL | EPCON_OEPSTL | EPCON_OEPRDY);
}

/* Arm OUT reception on EP0. The controller ignores the OEPRDY write while its overwrite /
 * overrun flags are set (they latch when a SETUP arrives before the previous transfer's
 * events were served, and can re-latch after the first clear), so clear them first, as
 * the factory firmware does. Called at every step of a transfer: a status OUT that is
 * never armed is NAKed until the host times out. */
static void ep0_arm_out(void)
{
    USBIF1 &= (uint8_t)~(USBIF1_OW | USBIF1_OVER);
    EP0CON |= EPCON_OEPRDY;
}

static void ep0_ack_status_in(void)
{
    ep0_arm_out();
    s_ep0_stage = EP0_STATUS_IN;
    IEP0CNT &= 0xF0u;
    EP0CON |= EPCON_IEPRDY;
}

static void ep0_send_next_chunk(void)
{
    uint8_t n, i;
    ep0_arm_out();                  /* keep the status OUT armed (see ep0_arm_out) */
    if (s_in_done) {
        s_ep0_stage = EP0_STATUS_OUT;
        return;
    }
    n = (s_in_left > EP0_BUF_SIZE) ? (uint8_t)EP0_BUF_SIZE : s_in_left;
    if (s_in_from_xdata) {
        for (i = 0u; i < n; i++) {
            EP0_IN_BUF[i] = s_ep0_tx_buf[(uint8_t)(s_in_xdata_off + i)];
        }
        s_in_xdata_off = (uint8_t)(s_in_xdata_off + n);
    } else {
        for (i = 0u; i < n; i++) {
            EP0_IN_BUF[i] = s_in_code_ptr[i];
        }
        s_in_code_ptr += n;
    }
    IEP0CNT = (uint8_t)((IEP0CNT & 0xF0u) | n);
    EP0CON |= EPCON_IEPRDY;

    s_in_left = (uint8_t)(s_in_left - n);
    s_in_done = (n < EP0_BUF_SIZE) || (s_in_left == 0u && s_in_exact_wlen);
}

static void ep0_begin_in(uint8_t len)
{
    if (s_wlen == 0u) {
        ep0_ack_status_in();
        return;
    }
    if (len > s_wlen) {
        len = s_wlen;
    }
    s_in_left       = len;
    s_in_exact_wlen = (len == s_wlen);
    s_in_done       = 0;
    s_ep0_stage     = EP0_DATA_IN;
    ep0_send_next_chunk();
}

static void ep0_start_in_code(const __code uint8_t *ptr, uint8_t len)
{
    s_in_from_xdata = 0;
    s_in_code_ptr   = ptr;
    ep0_begin_in(len);
}

static void ep0_start_in_xdata(uint8_t len)
{
    s_in_from_xdata = 1;
    s_in_xdata_off  = 0u;
    ep0_begin_in(len);
}

static void ep0_send_byte(uint8_t b0)
{
    s_ep0_tx_buf[0] = b0;
    ep0_start_in_xdata(1u);
}

static void ep0_send_status(uint8_t b0)
{
    s_ep0_tx_buf[0] = b0;
    s_ep0_tx_buf[1] = 0u;
    ep0_start_in_xdata(2u);
}

static void ep0_start_out(uint8_t target)
{
    if (s_wlen == 0u || s_wlen > sizeof(s_ep0_rx_buf)) {
        ep0_stall();
        return;
    }
    s_out_target   = target;
    s_out_expected = s_wlen;
    s_out_got      = 0u;
    s_ep0_stage    = EP0_DATA_OUT;
    ep0_arm_out();
}

/* Called from the main loop. Interrupts are masked only for the short copy. */
void usb_publish_vendor_response(const __xdata uint8_t *resp)
{
    uint8_t i;
    __bit saved_ea = EA;
    EA = 0;
    for (i = 0u; i < REPORT_VENDOR_TOTAL_LEN; i++) {
        g_vresp[i] = resp[i];
    }
    g_vreq_pending = 0u;
    EA = saved_ea;
}

static void build_vendor_tx(void)
{
    uint8_t i;
    for (i = 0u; i < REPORT_VENDOR_TOTAL_LEN; i++) {
        s_ep0_tx_buf[i] = g_vresp[i];
    }
    s_ep0_tx_buf[0] = REPORT_ID_VENDOR;
    if (g_vreq_pending) {
        s_ep0_tx_buf[1] = g_vreq[1];
        s_ep0_tx_buf[2] = VSTATUS_BUSY;
    }
}

static void handle_vendor_rx(void)
{
    uint8_t i;
    if (s_ep0_rx_buf[0] != REPORT_ID_VENDOR || g_vreq_pending) {
        return; /* a request is still being processed: host sees BUSY and retries */
    }
    for (i = 0u; i < REPORT_VENDOR_TOTAL_LEN; i++) {
        g_vreq[i] = s_ep0_rx_buf[i];
    }
    g_vreq_pending = 1u;
}

static void handle_setup_packet(void)
{
    uint8_t bmReq    = EP0_OUT_BUF[0];
    uint8_t bReq     = EP0_OUT_BUF[1];
    uint8_t wValL    = EP0_OUT_BUF[2];
    uint8_t wValH    = EP0_OUT_BUF[3];
    uint8_t wIdxL    = EP0_OUT_BUF[4];
    uint8_t req_type = (uint8_t)(bmReq & 0x60u);
    uint8_t recip    = (uint8_t)(bmReq & 0x1Fu);
    uint8_t dir_in   = (uint8_t)(bmReq & 0x80u);
    uint8_t i;

    /* Every descriptor and report on this device is < 255 B; clamp wLength >= 256 to 0xFF */
    s_wlen = EP0_OUT_BUF[7] ? 0xFFu : EP0_OUT_BUF[6];

    if (req_type == 0x00u) {
        switch (bReq) {
        case 0x00u: /* GET_STATUS */
            if (dir_in) {
                if (recip == 0x00u) {
                    ep0_send_status(s_remote_wakeup ? 2u : 0u);
                    return;
                }
                if (recip == 0x01u && wIdxL <= 1u) {
                    ep0_send_status(0u);
                    return;
                }
                if (recip == 0x02u) {
                    ep0_send_status(((wIdxL == 0x81u && (EP1CON & EPCON_IEPSTL)) ||
                                     (wIdxL == 0x82u && (EP2CON & EPCON_IEPSTL))) ? 1u : 0u);
                    return;
                }
            }
            break;

        case 0x01u: /* CLEAR_FEATURE */
        case 0x03u: /* SET_FEATURE */
            if (!dir_in) {
                uint8_t set = (bReq == 0x03u) ? 1u : 0u;
                if (recip == 0x00u && wValL == 1u) {        /* DEVICE_REMOTE_WAKEUP */
                    s_remote_wakeup = set;
                    ep0_ack_status_in();
                    return;
                }
                if (recip == 0x02u && wValL == 0u) {        /* ENDPOINT_HALT */
                    if (wIdxL == 0x81u) {
                        if (set) { EP1CON |= EPCON_IEPSTL; }
                        else     { EP1CON &= (uint8_t)~(EPCON_IEPSTL | EPCON_IEPDTG); }
                        ep0_ack_status_in();
                        return;
                    }
                    if (wIdxL == 0x82u) {
                        if (set) { EP2CON |= EPCON_IEPSTL; }
                        else     { EP2CON &= (uint8_t)~(EPCON_IEPSTL | EPCON_IEPDTG); }
                        ep0_ack_status_in();
                        return;
                    }
                }
            }
            break;

        case 0x05u: /* SET_ADDRESS */
            if (!dir_in && recip == 0x00u) {
                s_pending_addr = (uint8_t)(wValL & 0x7Fu);
                s_addr_pending = 1;
                ep0_ack_status_in();
                return;
            }
            break;

        case 0x06u: /* GET_DESCRIPTOR */
            if (dir_in) {
                if (wValH == 0x01u) { ep0_start_in_code(k_dev_desc, sizeof(k_dev_desc)); return; }
                if (wValH == 0x02u) { ep0_start_in_code(k_cfg_desc, sizeof(k_cfg_desc)); return; }
                if (wValH == 0x03u) {
                    if (wValL == 0u) { ep0_start_in_code(k_str0, sizeof(k_str0)); return; }
                    if (wValL == 1u) { ep0_start_in_code(k_str1, sizeof(k_str1)); return; }
                    if (wValL == 2u) { ep0_start_in_code(k_str2, sizeof(k_str2)); return; }
                    if (wValL == 3u) { ep0_start_in_code(k_str3, sizeof(k_str3)); return; }
                }
                if (wValH == 0x21u) {
                    if (wIdxL == 0u) { ep0_start_in_code(&k_cfg_desc[18], 9u); return; }
                    if (wIdxL == 1u) { ep0_start_in_code(&k_cfg_desc[43], 9u); return; }
                }
                if (wValH == 0x22u) {
                    if (wIdxL == 0u) { ep0_start_in_code(k_hid_desc_if0, sizeof(k_hid_desc_if0)); return; }
                    if (wIdxL == 1u) { ep0_start_in_code(k_hid_desc_if1, sizeof(k_hid_desc_if1)); return; }
                }
            }
            break;

        case 0x08u: /* GET_CONFIGURATION */
            if (dir_in && recip == 0x00u) {
                ep0_send_byte(g_usb_configured);
                return;
            }
            break;

        case 0x09u: /* SET_CONFIGURATION */
            if (!dir_in && recip == 0x00u && wValL <= 1u) {
                g_usb_configured = wValL;
                g_usb_suspended  = 0u;
                g_usb_reset_seen = 1u;
                USBIE1 = USBIE1_ACTIVE;
                EP1CON = 0u;
                EP2CON = 0u;
                ep0_ack_status_in();
                return;
            }
            break;

        case 0x0Au: /* GET_INTERFACE */
            if (dir_in && recip == 0x01u && wIdxL <= 1u) {
                ep0_send_byte(0u);
                return;
            }
            break;

        case 0x0Bu: /* SET_INTERFACE */
            if (!dir_in && recip == 0x01u && wIdxL <= 1u && wValL == 0u) {
                ep0_ack_status_in();
                return;
            }
            break;
        }
    } else if (req_type == 0x20u && recip == 0x01u) {
        switch (bReq) {
        case 0x01u: /* GET_REPORT */
            if (dir_in) {
                if (wIdxL == 0u && wValH == 0x01u) {
                    s_ep0_tx_buf[0] = g_mouse_btns;
                    for (i = 1u; i < MOUSE_REPORT_LEN; i++) {
                        s_ep0_tx_buf[i] = 0u;
                    }
                    ep0_start_in_xdata(g_usb_boot_protocol ? 3u : MOUSE_REPORT_LEN);
                    return;
                }
                if (wIdxL == 1u && wValH == 0x01u) {
                    if (wValL == REPORT_ID_KEYBOARD) {
                        s_ep0_tx_buf[0] = REPORT_ID_KEYBOARD;
                        for (i = 1u; i < 9u; i++) { s_ep0_tx_buf[i] = g_kbd_rep[i]; }
                        ep0_start_in_xdata(9u);
                        return;
                    }
                    if (wValL == REPORT_ID_CONSUMER) {
                        s_ep0_tx_buf[0] = REPORT_ID_CONSUMER;
                        s_ep0_tx_buf[1] = g_cons_rep[1];
                        s_ep0_tx_buf[2] = g_cons_rep[2];
                        ep0_start_in_xdata(3u);
                        return;
                    }
                }
                if (wIdxL == 1u && wValH == 0x03u && wValL == REPORT_ID_ISP) {
                    s_ep0_tx_buf[0] = REPORT_ID_ISP;
                    for (i = 1u; i < REPORT_ISP_TOTAL_LEN; i++) {
                        s_ep0_tx_buf[i] = 0u;
                    }
                    ep0_start_in_xdata(REPORT_ISP_TOTAL_LEN);
                    return;
                }
                if (wIdxL == 1u && wValH == 0x03u && wValL == REPORT_ID_VENDOR) {
                    build_vendor_tx();
                    ep0_start_in_xdata(REPORT_VENDOR_TOTAL_LEN);
                    return;
                }
            }
            break;

        case 0x09u: /* SET_REPORT */
            if (!dir_in) {
                if (wIdxL == 1u && wValH == 0x02u && wValL == REPORT_ID_KEYBOARD) {
                    ep0_start_out(OUT_TARGET_LED); /* keyboard LED output: accepted, ignored */
                    return;
                }
                if (wIdxL == 1u && wValH == 0x03u && wValL == REPORT_ID_ISP) {
                    ep0_start_out(OUT_TARGET_ISP05);
                    return;
                }
                if (wIdxL == 1u && wValH == 0x03u && wValL == REPORT_ID_VENDOR) {
                    ep0_start_out(OUT_TARGET_VEND08);
                    return;
                }
            }
            break;

        case 0x02u: /* GET_IDLE */
            if (dir_in && wIdxL <= 1u) {
                ep0_send_byte(s_idle_rate);
                return;
            }
            break;

        case 0x0Au: /* SET_IDLE */
            if (!dir_in && wIdxL <= 1u) {
                s_idle_rate = wValH;
                ep0_ack_status_in();
                return;
            }
            break;

        case 0x03u: /* GET_PROTOCOL */
            if (dir_in && wIdxL == 0u) {
                ep0_send_byte(g_usb_boot_protocol ? 0u : 1u);
                return;
            }
            break;

        case 0x0Bu: /* SET_PROTOCOL */
            if (!dir_in && wIdxL == 0u) {
                g_usb_boot_protocol = (wValL == 0u) ? 1u : 0u;
                g_usb_reset_seen    = 1u;
                ep0_ack_status_in();
                return;
            }
            break;
        }
    }

    ep0_stall();
}

static void reset_usb_hw_and_state(void)
{
    g_usb_configured    = 0u;
    g_usb_boot_protocol = 0u;
    g_usb_suspended     = 0u;
    g_usb_reset_seen    = 1u;
    s_ep0_stage         = EP0_IDLE;
    s_pending_addr      = 0u;
    s_addr_pending      = 0;
    s_isp_after_ack     = 0;
    s_remote_wakeup     = 0;
    s_idle_rate         = 0u;
    s_out_target        = OUT_TARGET_NONE;

    USBADDR = 0u;
    USBIF1  = 0u;
    USBIF2  = 0u;
    USBIE1  = USBIE1_ACTIVE;
    USBIE2  = (uint8_t)(USBIF2_OEP0 | USBIF2_IEP0);
    USBCON  = (uint8_t)(USBCON_ENUSB | USBCON_SW1CON);
    EP0CON  = EPCON_OEPRDY;
    EP1CON  = 0u;
    EP2CON  = 0u;
}

void usb_init(void)
{
    uint8_t i;
    g_usb_isp_requested = 0u;
    g_vreq_pending      = 0u;
    for (i = 0u; i < REPORT_VENDOR_TOTAL_LEN; i++) {
        g_vresp[i] = 0u;
    }
    reset_usb_hw_and_state();
    IPH1 |= IEN1_EUSB;
    IPL1 |= IEN1_EUSB;
    IEN1 |= IEN1_EUSB;
}

void usb_remote_wakeup(void)
{
    __bit saved_ea = EA;
    EA = 0;
    if (g_usb_suspended && s_remote_wakeup) {
        g_usb_suspended = 0u;
        USBIE1 = USBIE1_ACTIVE;
        USBCON &= (uint8_t)~USBCON_GOSUSP;
        USBCON |= USBCON_WKUP;
    }
    EA = saved_ea;
}

void usb_isr(void) __interrupt(INT_VEC_USB)
{
    uint8_t if1 = USBIF1;
    uint8_t if2;

    if (if1 & (uint8_t)(USBIF1_USBRST | USBIF1_PUP)) {
        USBIF1 &= (uint8_t)~(USBIF1_USBRST | USBIF1_PUP);
        USBCON |= USBCON_SWRST;
        __asm
            nop
            nop
            nop
            nop
            nop
            nop
        __endasm;
        USBCON &= (uint8_t)~USBCON_SWRST;
        reset_usb_hw_and_state();
        return;
    }

    if (if1 & (uint8_t)(USBIF1_RESM | USBIF1_SOF | USBIF1_SETUP)) {
        if (g_usb_suspended) {
            g_usb_suspended = 0u;
            USBIE1 = USBIE1_ACTIVE;
        }
    } else if ((if1 & USBIF1_SUSP) && g_usb_configured) {
        g_usb_suspended = 1u;
        USBIE1 = USBIE1_SUSP;
    }

    if (if1 & (uint8_t)(USBIF1_SOF | USBIF1_RESM | USBIF1_SUSP)) {
        USBIF1 &= (uint8_t)~(USBIF1_SOF | USBIF1_RESM | USBIF1_SUSP);
    }

    /* Same order as the factory firmware: acknowledge SETUP first, then the overwrite and
     * overrun flags as a separate write. Measured on the mouse: clearing all three in one
     * write left EP0 dead (no IN answered) after a SETUP that overran the previous transfer. */
    if (if1 & USBIF1_SETUP) {
        USBIF1 &= (uint8_t)~USBIF1_SETUP;
    }
    if (if1 & (uint8_t)(USBIF1_SETUP | USBIF1_OW | USBIF1_OVER)) {
        USBIF1 &= (uint8_t)~(USBIF1_OW | USBIF1_OVER);
        if (if1 & (uint8_t)(USBIF1_OW | USBIF1_OVER)) {
            if (!(if1 & USBIF1_SETUP) && s_ep0_stage != EP0_IDLE) {
                ep0_arm_out();
            }
        }
    }

    if (if1 & USBIF1_SETUP) {
        if ((USBIF2 & USBIF2_IEP0) && s_ep0_stage == EP0_STATUS_IN) {
            if (s_addr_pending) {
                s_addr_pending = 0;
                USBADDR = s_pending_addr;
            }
            if (s_isp_after_ack) {
                s_isp_after_ack = 0;
                g_usb_isp_requested = 1u;
            }
        }
        USBIF2 &= (uint8_t)~(USBIF2_IEP0 | USBIF2_OEP0);
        s_ep0_stage     = EP0_IDLE;
        s_addr_pending  = 0;
        s_isp_after_ack = 0;
        handle_setup_packet();
    }

    if2 = USBIF2;

    if (if2 & USBIF2_OEP0) {
        USBIF2 &= (uint8_t)~USBIF2_OEP0;
        if (s_ep0_stage == EP0_DATA_OUT) {
            uint8_t cnt = (uint8_t)(OEP0CNT & 0x0Fu);
            uint8_t i;
            for (i = 0u; i < cnt; i++) {
                if ((uint8_t)(s_out_got + i) < sizeof(s_ep0_rx_buf)) {
                    s_ep0_rx_buf[(uint8_t)(s_out_got + i)] = EP0_OUT_BUF[i];
                }
            }
            s_out_got = (uint8_t)(s_out_got + cnt);

            if (s_out_got >= s_out_expected || cnt < EP0_BUF_SIZE) {
                if (s_out_target == OUT_TARGET_ISP05 && s_out_got >= 2u) {
                    if (s_ep0_rx_buf[0] == REPORT_ID_ISP &&
                        s_ep0_rx_buf[1] == ISP_CMD_ENTER_BOOTLOADER) {
                        s_isp_after_ack = 1;
                    }
                } else if (s_out_target == OUT_TARGET_VEND08 && s_out_got >= 2u) {
                    handle_vendor_rx();
                }
                s_out_target = OUT_TARGET_NONE;
                ep0_ack_status_in();
            } else {
                ep0_arm_out();
            }
        } else {
            /* Status packet of an IN transfer (or a stray OUT): transfer over; re-arm OUT
             * reception the way the factory firmware does (clear the overrun flag first). */
            s_ep0_stage = EP0_IDLE;
            ep0_arm_out();
        }
    }

    if (if2 & USBIF2_IEP0) {
        USBIF2 &= (uint8_t)~USBIF2_IEP0;
        if (s_ep0_stage == EP0_DATA_IN) {
            ep0_send_next_chunk();
        } else if (s_ep0_stage == EP0_STATUS_IN) {
            s_ep0_stage = EP0_IDLE;
            if (s_addr_pending) {
                s_addr_pending = 0;
                USBADDR = s_pending_addr;
            }
            if (s_isp_after_ack) {
                s_isp_after_ack = 0;
                g_usb_isp_requested = 1u;
            }
        }
    }

    if (if2 & (uint8_t)(USBIF2_IEP1 | USBIF2_IEP2)) {
        USBIF2 &= (uint8_t)~(USBIF2_IEP1 | USBIF2_IEP2);
    }
}

uint8_t usb_try_send_mouse(const __xdata uint8_t *rep7)
{
    uint8_t i;
    if (!g_usb_configured) {
        return 1u;
    }
    if (g_usb_suspended || (EP1CON & EPCON_IEPRDY)) {
        return 0u;
    }
    if (g_usb_boot_protocol) {
        /* Boot protocol: buttons, X, Y as int8 (clamped) */
        int16_t x = (int16_t)((uint16_t)rep7[1] | ((uint16_t)rep7[2] << 8));
        int16_t y = (int16_t)((uint16_t)rep7[3] | ((uint16_t)rep7[4] << 8));
        if (x > 127)  { x = 127; }
        if (x < -127) { x = -127; }
        if (y > 127)  { y = 127; }
        if (y < -127) { y = -127; }
        EP1_IN_BUF[0] = rep7[0];
        EP1_IN_BUF[1] = (uint8_t)x;
        EP1_IN_BUF[2] = (uint8_t)y;
        IEP1CNT = (uint8_t)((IEP1CNT & 0xE0u) | 3u);
    } else {
        for (i = 0u; i < MOUSE_REPORT_LEN; i++) {
            EP1_IN_BUF[i] = rep7[i];
        }
        IEP1CNT = (uint8_t)((IEP1CNT & 0xE0u) | MOUSE_REPORT_LEN);
    }
    EP1CON |= EPCON_IEPRDY;
    return 1u;
}

uint8_t usb_try_send_ep2(const __xdata uint8_t *buf, uint8_t len)
{
    uint8_t i;
    if (!g_usb_configured || len > 16u) {
        return 1u;
    }
    if (g_usb_suspended || (EP2CON & EPCON_IEPRDY)) {
        return 0u;
    }
    for (i = 0u; i < len; i++) {
        EP2_IN_BUF[i] = buf[i];
    }
    IEP2CNT = (uint8_t)((IEP2CNT & 0x80u) | len);
    EP2CON |= EPCON_IEPRDY;
    return 1u;
}
