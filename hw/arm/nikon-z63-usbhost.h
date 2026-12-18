/* SPDX-License-Identifier: GPL-2.0-or-later */
#ifndef HW_ARM_NIKON_Z63_USBHOST_PUBLIC_H
#define HW_ARM_NIKON_Z63_USBHOST_PUBLIC_H

/*
 * Nikon Z 6III -- a USB host on the other end of the camera's USB port,
 * and a USB/IP server in front of it (-machine usbip=).
 *
 * SPDX-License-Identifier: GPL-2.0-or-later
 *
 * The camera is a USB device (nikon-z63-dwc3.h); a device needs a host.
 * This is that host, reduced to what a host controller does for one
 * device on one port:
 *
 *   - when the camera comes on the bus (the driver's run bit) it resets
 *     the port 20 ms later, as a hub does on a connect -- the reset is
 *     what makes the controller post Reset and ConnectDone;
 *   - it runs transfers: a control transfer as its three stages (SETUP,
 *     the data stage IN or OUT, the status stage the other way), a bulk
 *     transfer as tokens until it is full or a packet comes back short
 *     (or, OUT, until every byte has gone); a NAK is retried when the
 *     controller says an endpoint was armed, and every millisecond
 *     otherwise; a STALL ends the transfer;
 *   - after each reset it reads the device descriptor, sets address 1 and
 *     reads the configuration descriptor, for the USB/IP device list and
 *     the log.
 *
 * USB/IP (the protocol of Linux's usbip-host / vhci-hcd, version 1.1.1)
 * is the outside: OP_REQ_DEVLIST, OP_REQ_IMPORT of bus id "1-1", then
 * CMD_SUBMIT / RET_SUBMIT and CMD_UNLINK / RET_UNLINK, one client at a
 * time. A Linux host should attach it with `usbip attach -r <host> -b
 * 1-1` (TCP, usbip=tcp:<addr>:3240) and gphoto2 talk PTP to it as to the
 * real one -- not tried; what is tried is z63-tools/ptp.py, a client for
 * hosts without vhci-hcd (macOS): descriptors, PTP info/ls/get, a remote
 * release.
 * The transfers are the client's own: this side configures nothing and
 * speaks no class protocol.
 *
 * -machine usbip=<path> | unix:<path> | tcp:<host>:<port> | <host>:<port>
 */

#ifndef HW_ARM_NIKON_Z63_USBHOST_H
#define HW_ARM_NIKON_Z63_USBHOST_H

#include "qemu/sockets.h"
#include "qemu/main-loop.h"
#include "qapi/qapi-types-sockets.h"

#define Z63_USBHOST_PIPES       32      /* (ep & 0xf) | in << 4 */
#define Z63_USBHOST_RETRY_NS    (1 * SCALE_MS)
#define Z63_USBHOST_RESET_NS    (20 * SCALE_MS)
#define Z63_USBHOST_BULK_MAXP   512     /* high speed bulk */
#define Z63_USBHOST_MAX_LEN     (16 * MiB)

#define Z63_USBIP_VERSION       0x0111
#define Z63_USBIP_REQ_IMPORT    0x8003
#define Z63_USBIP_REP_IMPORT    0x0003
#define Z63_USBIP_REQ_DEVLIST   0x8005
#define Z63_USBIP_REP_DEVLIST   0x0005
#define Z63_USBIP_CMD_SUBMIT    1
#define Z63_USBIP_CMD_UNLINK    2
#define Z63_USBIP_RET_SUBMIT    3
#define Z63_USBIP_RET_UNLINK    4
#define Z63_USBIP_DEVICE_SIZE   312
#define Z63_USBIP_BUSID         "1-1"

typedef struct Z63UsbHost Z63UsbHost;
typedef struct Z63UsbXfer Z63UsbXfer;

typedef void (*Z63UsbDone)(Z63UsbHost *h, Z63UsbXfer *x);

enum { Z63X_SETUP, Z63X_DATA, Z63X_STATUS, Z63X_BULK };

struct Z63UsbXfer {
    QTAILQ_ENTRY(Z63UsbXfer) link;
    uint8_t ep;                 /* address: number | 0x80 for IN */
    bool control;
    uint8_t setup[8];
    bool in;                    /* data direction */
    uint8_t *data;
    uint32_t len, actual;
    int phase;
    int status;                 /* 0, or a negative errno (USB/IP's) */
    Z63UsbDone done;
    uint32_t seqnum;            /* USB/IP; 0 for the host's own */
    bool orphan;                /* its client is gone or unlinked it */
};

typedef struct Z63UsbPipe {
    QTAILQ_HEAD(, Z63UsbXfer) q;
    bool waiting;               /* the head was NAKed */
} Z63UsbPipe;

typedef struct Z63UsbIpConn {
    int fd;
    uint8_t hdr[48];
    unsigned have, need;
    uint8_t *body;
    unsigned body_len;
    int state;
    GByteArray *out;
} Z63UsbIpConn;

enum { Z63IP_OP, Z63IP_BUSID, Z63IP_URB, Z63IP_DATA };

struct Z63UsbHost {
    Z63Dwc3 *ctl;               /* the camera's controller */
    bool ready;                 /* reset done: tokens may go */
    QEMUTimer *reset_timer;
    QEMUTimer *retry_timer;
    QEMUBH *kick_bh;
    Z63UsbPipe pipe[Z63_USBHOST_PIPES];
    /* what the device said about itself after the last reset */
    uint8_t dev_desc[18];
    uint8_t cfg_desc[1024];
    unsigned cfg_len;
    bool desc_valid;
    /* USB/IP */
    char *addr;
    int listen_fd;
    Z63UsbIpConn *conn;
    uint64_t submits;
};

unsigned z63_usbhost_pipe_of(uint8_t ep);

/* ---------------------------------------------------------------- */
/* Transfers                                                         */
/* ---------------------------------------------------------------- */

int z63_usbhost_token(Z63UsbHost *h, Z63UsbXfer *x, int pid,
                             void *buf, uint32_t len, uint32_t *moved);

/* One step of the head transfer: true when it moved (or ended), false
 * when the device NAKed and the pipe has to wait. */
bool z63_usbhost_step(Z63UsbHost *h, Z63UsbXfer *x, bool *finished);

void z63_usbhost_run(Z63UsbHost *h, Z63UsbPipe *pipe);

void z63_usbhost_kick(void *opaque);

void z63_usbhost_submit(Z63UsbHost *h, Z63UsbXfer *x);

/* Every queued transfer ends with `status`, its owner told. */
void z63_usbhost_fail_all(Z63UsbHost *h, int status);

/* The controller armed an endpoint (nikon-z63-dwc3.h): try again, from
 * the main loop rather than from inside its register write. */
void z63_usbhost_ep_armed(void *opaque, unsigned phys);

/* ---------------------------------------------------------------- */
/* The host's own reads after a reset                                */
/* ---------------------------------------------------------------- */

void z63_usbhost_control(Z63UsbHost *h, uint8_t type, uint8_t req,
                                uint16_t value, uint16_t index,
                                uint16_t length, Z63UsbDone done);

void z63_usbhost_free(Z63UsbXfer *x);

void z63_usbhost_got_config(Z63UsbHost *h, Z63UsbXfer *x);

void z63_usbhost_got_config9(Z63UsbHost *h, Z63UsbXfer *x);

void z63_usbhost_set_address(Z63UsbHost *h, Z63UsbXfer *x);

void z63_usbhost_got_device(Z63UsbHost *h, Z63UsbXfer *x);

void z63_usbhost_reset_tick(void *opaque);

/* ---------------------------------------------------------------- */
/* On and off the bus (the controller's run bit)                     */
/* ---------------------------------------------------------------- */

void z63_usbhost_attached(void *opaque);

void z63_usbhost_detached(void *opaque);

/* ---------------------------------------------------------------- */
/* USB/IP                                                            */
/* ---------------------------------------------------------------- */

void z63_usbip_close(Z63UsbHost *h);

void z63_usbip_flush(void *opaque);

void z63_usbip_send(Z63UsbHost *h, const void *buf, size_t len);

void z63_usbip_read(void *opaque);

/* The usbip_usb_device record: 312 bytes, big-endian. */
void z63_usbip_device(Z63UsbHost *h, uint8_t *d);

void z63_usbip_devlist(Z63UsbHost *h);

void z63_usbip_import(Z63UsbHost *h, const char *busid);

void z63_usbip_ret_submit(Z63UsbHost *h, Z63UsbXfer *x);

void z63_usbip_submit(Z63UsbHost *h, const uint8_t *hdr,
                             uint8_t *data, uint32_t len);

void z63_usbip_unlink(Z63UsbHost *h, const uint8_t *hdr);

void z63_usbip_accept(void *opaque);

void z63_usbip_listen(Z63UsbHost *h, Error **errp);

/* ---------------------------------------------------------------- */
/* The host                                                          */
/* ---------------------------------------------------------------- */

void z63_usbhost_init(Z63UsbHost *h, Z63Dwc3 *ctl, const char *addr,
                             Error **errp);

#endif /* HW_ARM_NIKON_Z63_USBHOST_H */

#endif /* HW_ARM_NIKON_Z63_USBHOST_PUBLIC_H */
