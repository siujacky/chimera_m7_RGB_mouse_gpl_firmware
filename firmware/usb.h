/* SPDX-License-Identifier: GPL-3.0-or-later */
/*
 * USB composite HID stack for the Mouse GPL firmware (derived from the Chimera KM7 GPL stack).
 *
 * Copyright (C) 2026 Chimera KM7 GPL Contributors
 * Copyright (C) 2026 Mouse GPL Contributors
 */
#ifndef MOUSE_USB_H
#define MOUSE_USB_H

#include <stdint.h>
#include "protocol.h"

extern volatile __data uint8_t g_usb_configured;
extern volatile __data uint8_t g_usb_boot_protocol;
extern volatile __data uint8_t g_usb_isp_requested;
extern volatile __data uint8_t g_usb_suspended;
extern volatile __data uint8_t g_usb_reset_seen;

/* Vendor request mailbox: written by the USB ISR, consumed by the main loop */
extern volatile __xdata uint8_t g_vreq_pending;
extern __xdata uint8_t g_vreq[REPORT_VENDOR_TOTAL_LEN];
/* Main loop publishes a response with usb_publish_vendor_response() */
void    usb_publish_vendor_response(const __xdata uint8_t *resp);

void    usb_init(void);
void    usb_remote_wakeup(void);
void    usb_isr(void) __interrupt(7);

/* Non-blocking senders: return 1 if queued (or not configured), 0 if the endpoint is busy */
uint8_t usb_try_send_mouse(const __xdata uint8_t *rep7);
uint8_t usb_try_send_ep2(const __xdata uint8_t *buf, uint8_t len);

#endif /* MOUSE_USB_H */
