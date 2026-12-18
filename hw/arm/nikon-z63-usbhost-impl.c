// SPDX-License-Identifier: GPL-2.0-or-later
#include "hw/arm/nikon-z63-internal.h"

unsigned z63_usbhost_pipe_of(uint8_t ep)
{
    return (ep & 0x0f) | ((ep & 0x80) && (ep & 0x0f) ? 0x10 : 0);
}

int z63_usbhost_token(Z63UsbHost *h, Z63UsbXfer *x, int pid,
                             void *buf, uint32_t len, uint32_t *moved)
{
    return z63_dwc3_token(h->ctl, pid, x->ep & 0x0f, buf, len, moved);
}

bool z63_usbhost_step(Z63UsbHost *h, Z63UsbXfer *x, bool *finished)
{
    uint32_t moved = 0;
    int st;

    *finished = false;
    if (!h->ctl->on_bus || !h->ready) {
        x->status = -ESHUTDOWN;
        *finished = true;
        return true;
    }
    switch (x->phase) {
    case Z63X_SETUP:
        st = z63_usbhost_token(h, x, Z63_TOK_SETUP, x->setup, 8, &moved);
        if (st == Z63_TOK_OK) {
            x->phase = x->len ? Z63X_DATA : Z63X_STATUS;
        }
        break;
    case Z63X_DATA:
        st = z63_usbhost_token(h, x, x->in ? Z63_TOK_IN : Z63_TOK_OUT,
                               x->data + x->actual, x->len - x->actual,
                               &moved);
        if (st == Z63_TOK_OK) {
            x->actual += moved;
            if (x->in || x->actual >= x->len || !moved) {
                x->phase = Z63X_STATUS;
            }
        }
        break;
    case Z63X_STATUS:
        st = z63_usbhost_token(h, x, x->in && x->len ? Z63_TOK_OUT
                                                     : Z63_TOK_IN,
                               NULL, 0, &moved);
        if (st == Z63_TOK_OK) {
            x->status = 0;
            *finished = true;
        }
        break;
    default:    /* bulk */
        st = z63_usbhost_token(h, x, x->in ? Z63_TOK_IN : Z63_TOK_OUT,
                               x->data + x->actual, x->len - x->actual,
                               &moved);
        if (st == Z63_TOK_OK) {
            if (!x->in && !moved && x->len) {
                st = Z63_TOK_NAK;           /* nothing taken: wait */
                break;
            }
            x->actual += moved;
            if (x->in ? (moved == 0 || moved % Z63_USBHOST_BULK_MAXP ||
                         x->actual >= x->len)
                      : x->actual >= x->len) {
                x->status = 0;
                *finished = true;
            }
        }
        break;
    }
    if (st == Z63_TOK_NAK) {
        return false;
    }
    if (st != Z63_TOK_OK) {
        x->status = -EPIPE;
        *finished = true;
    }
    return true;
}

void z63_usbhost_run(Z63UsbHost *h, Z63UsbPipe *pipe)
{
    Z63UsbXfer *x;

    pipe->waiting = false;
    while ((x = QTAILQ_FIRST(&pipe->q)) != NULL) {
        bool finished;

        if (!z63_usbhost_step(h, x, &finished)) {
            pipe->waiting = true;
            if (!timer_pending(h->retry_timer)) {
                timer_mod(h->retry_timer,
                          qemu_clock_get_ns(QEMU_CLOCK_VIRTUAL) +
                          Z63_USBHOST_RETRY_NS);
            }
            return;
        }
        if (finished) {
            QTAILQ_REMOVE(&pipe->q, x, link);
            x->done(h, x);
        }
    }
}

void z63_usbhost_kick(void *opaque)
{
    Z63UsbHost *h = opaque;

    for (unsigned i = 0; i < Z63_USBHOST_PIPES; i++) {
        if (h->pipe[i].waiting) {
            z63_usbhost_run(h, &h->pipe[i]);
        }
    }
}

void z63_usbhost_submit(Z63UsbHost *h, Z63UsbXfer *x)
{
    Z63UsbPipe *pipe = &h->pipe[z63_usbhost_pipe_of(x->ep)];
    bool idle = QTAILQ_EMPTY(&pipe->q);

    x->phase = x->control ? Z63X_SETUP : Z63X_BULK;
    QTAILQ_INSERT_TAIL(&pipe->q, x, link);
    if (idle) {
        z63_usbhost_run(h, pipe);
    }
}

void z63_usbhost_fail_all(Z63UsbHost *h, int status)
{
    for (unsigned i = 0; i < Z63_USBHOST_PIPES; i++) {
        Z63UsbXfer *x;

        h->pipe[i].waiting = false;
        while ((x = QTAILQ_FIRST(&h->pipe[i].q)) != NULL) {
            QTAILQ_REMOVE(&h->pipe[i].q, x, link);
            x->status = status;
            x->done(h, x);
        }
    }
}

void z63_usbhost_ep_armed(void *opaque, unsigned phys)
{
    Z63UsbHost *h = opaque;

    qemu_bh_schedule(h->kick_bh);
}

void z63_usbhost_control(Z63UsbHost *h, uint8_t type, uint8_t req,
                                uint16_t value, uint16_t index,
                                uint16_t length, Z63UsbDone done)
{
    Z63UsbXfer *x = g_new0(Z63UsbXfer, 1);

    x->ep = (type & 0x80) ? 0x80 : 0;
    x->control = true;
    x->in = type & 0x80;
    x->setup[0] = type;
    x->setup[1] = req;
    stw_le_p(x->setup + 2, value);
    stw_le_p(x->setup + 4, index);
    stw_le_p(x->setup + 6, length);
    x->len = length;
    x->data = g_malloc0(MAX(length, 1));
    x->done = done;
    z63_usbhost_submit(h, x);
}

void z63_usbhost_free(Z63UsbXfer *x)
{
    g_free(x->data);
    g_free(x);
}

void z63_usbhost_got_config(Z63UsbHost *h, Z63UsbXfer *x)
{
    if (!x->status && x->actual >= 9) {
        h->cfg_len = MIN(x->actual, sizeof(h->cfg_desc));
        memcpy(h->cfg_desc, x->data, h->cfg_len);
        h->desc_valid = true;
        error_report("Z63_USB: the camera enumerated -- %04x:%04x, class "
                     "%u, %u configuration(s), %u interface(s), %u bytes of "
                     "configuration%s", lduw_le_p(h->dev_desc + 8),
                     lduw_le_p(h->dev_desc + 10), h->dev_desc[4],
                     h->dev_desc[17], h->cfg_desc[4], h->cfg_len,
                     h->addr ? "; USB/IP bus id " Z63_USBIP_BUSID : "");
    } else {
        error_report("Z63_USB: configuration descriptor read failed (%d)",
                     x->status);
    }
    z63_usbhost_free(x);
}

void z63_usbhost_got_config9(Z63UsbHost *h, Z63UsbXfer *x)
{
    if (!x->status && x->actual >= 4) {
        uint16_t total = lduw_le_p(x->data + 2);

        z63_usbhost_control(h, 0x80, 6, 0x0200, 0,
                            MIN(total, sizeof(h->cfg_desc)),
                            z63_usbhost_got_config);
    } else {
        error_report("Z63_USB: configuration descriptor read failed (%d)",
                     x->status);
    }
    z63_usbhost_free(x);
}

void z63_usbhost_set_address(Z63UsbHost *h, Z63UsbXfer *x)
{
    if (!x->status) {
        z63_usbhost_control(h, 0x80, 6, 0x0200, 0, 9,
                            z63_usbhost_got_config9);
    } else {
        error_report("Z63_USB: SET_ADDRESS failed (%d)", x->status);
    }
    z63_usbhost_free(x);
}

void z63_usbhost_got_device(Z63UsbHost *h, Z63UsbXfer *x)
{
    if (!x->status && x->actual >= 18) {
        memcpy(h->dev_desc, x->data, 18);
        z63_usbhost_control(h, 0x00, 5, 1, 0, 0, z63_usbhost_set_address);
    } else {
        error_report("Z63_USB: device descriptor read failed (%d, %u "
                     "bytes)", x->status, x->actual);
    }
    z63_usbhost_free(x);
}

void z63_usbhost_reset_tick(void *opaque)
{
    Z63UsbHost *h = opaque;

    if (!h->ctl->on_bus) {
        return;
    }
    z63_dwc3_bus_reset(h->ctl);
    h->ready = true;
    h->desc_valid = false;
    error_report("Z63_USB: port reset -- reading the camera's descriptors");
    z63_usbhost_control(h, 0x80, 6, 0x0100, 0, 18, z63_usbhost_got_device);
}

void z63_usbhost_attached(void *opaque)
{
    Z63UsbHost *h = opaque;

    h->ready = false;
    timer_mod(h->reset_timer, qemu_clock_get_ns(QEMU_CLOCK_VIRTUAL) +
                              Z63_USBHOST_RESET_NS);
}

void z63_usbhost_detached(void *opaque)
{
    Z63UsbHost *h = opaque;

    h->ready = false;
    h->desc_valid = false;
    timer_del(h->reset_timer);
    z63_usbhost_fail_all(h, -ESHUTDOWN);
}

void z63_usbip_send(Z63UsbHost *h, const void *buf, size_t len)
{
    Z63UsbIpConn *c = h->conn;

    if (!c) {
        return;
    }
    g_byte_array_append(c->out, buf, len);
    z63_usbip_flush(h);
}

void z63_usbip_flush(void *opaque)
{
    Z63UsbHost *h = opaque;
    Z63UsbIpConn *c = h->conn;

    while (c && c->out->len) {
        ssize_t n = send(c->fd, c->out->data, c->out->len, 0);

        if (n < 0 && (errno == EAGAIN || errno == EWOULDBLOCK)) {
            break;
        }
        if (n <= 0) {
            z63_usbip_close(h);
            return;
        }
        g_byte_array_remove_range(c->out, 0, n);
    }
    if (c) {
        qemu_set_fd_handler(c->fd, z63_usbip_read,
                            c->out->len ? z63_usbip_flush : NULL, h);
    }
}

void z63_usbip_device(Z63UsbHost *h, uint8_t *d)
{
    memset(d, 0, Z63_USBIP_DEVICE_SIZE);
    pstrcpy((char *)d, 256, "/sys/devices/platform/nikon-z63/usb1/1-1");
    pstrcpy((char *)d + 256, 32, Z63_USBIP_BUSID);
    stl_be_p(d + 288, 1);                       /* busnum */
    stl_be_p(d + 292, 2);                       /* devnum */
    stl_be_p(d + 296, 3);                       /* speed: high */
    stw_be_p(d + 300, lduw_le_p(h->dev_desc + 8));
    stw_be_p(d + 302, lduw_le_p(h->dev_desc + 10));
    stw_be_p(d + 304, lduw_le_p(h->dev_desc + 12));
    d[306] = h->dev_desc[4];
    d[307] = h->dev_desc[5];
    d[308] = h->dev_desc[6];
    d[309] = 0;                                 /* configuration value */
    d[310] = h->dev_desc[17];
    d[311] = h->cfg_desc[4];
}

void z63_usbip_devlist(Z63UsbHost *h)
{
    g_autoptr(GByteArray) r = g_byte_array_new();
    uint8_t hdr[12], dev[Z63_USBIP_DEVICE_SIZE];

    stw_be_p(hdr, Z63_USBIP_VERSION);
    stw_be_p(hdr + 2, Z63_USBIP_REP_DEVLIST);
    stl_be_p(hdr + 4, 0);
    stl_be_p(hdr + 8, h->desc_valid ? 1 : 0);
    g_byte_array_append(r, hdr, sizeof(hdr));
    if (h->desc_valid) {
        z63_usbip_device(h, dev);
        g_byte_array_append(r, dev, sizeof(dev));
        /* each interface, alternate setting 0: class, subclass, protocol */
        for (unsigned o = 0; o + 9 <= h->cfg_len && h->cfg_desc[o];
             o += h->cfg_desc[o]) {
            if (h->cfg_desc[o + 1] == 4 && h->cfg_desc[o + 3] == 0) {
                uint8_t i[4] = { h->cfg_desc[o + 5], h->cfg_desc[o + 6],
                                 h->cfg_desc[o + 7], 0 };

                g_byte_array_append(r, i, 4);
            }
        }
    }
    z63_usbip_send(h, r->data, r->len);
}

void z63_usbip_import(Z63UsbHost *h, const char *busid)
{
    uint8_t r[8 + Z63_USBIP_DEVICE_SIZE];
    bool ok = h->desc_valid && !strncmp(busid, Z63_USBIP_BUSID, 32);

    stw_be_p(r, Z63_USBIP_VERSION);
    stw_be_p(r + 2, Z63_USBIP_REP_IMPORT);
    stl_be_p(r + 4, ok ? 0 : 1);
    if (ok) {
        z63_usbip_device(h, r + 8);
        h->conn->state = Z63IP_URB;
        error_report("Z63_USB: USB/IP client attached the camera");
    } else {
        error_report("Z63_USB: USB/IP import of '%.32s' refused -- %s",
                     busid, h->desc_valid ? "no such bus id"
                                          : "the camera is not on the bus");
    }
    z63_usbip_send(h, r, ok ? sizeof(r) : 8);
}

void z63_usbip_ret_submit(Z63UsbHost *h, Z63UsbXfer *x)
{
    if (!x->orphan && h->conn && h->conn->state >= Z63IP_URB) {
        uint8_t r[48] = { 0 };
        bool in = x->control ? x->in : (x->ep & 0x80);
        uint32_t data = in && !x->status ? x->actual : 0;

        stl_be_p(r, Z63_USBIP_RET_SUBMIT);
        stl_be_p(r + 4, x->seqnum);
        stl_be_p(r + 20, (uint32_t)x->status);
        stl_be_p(r + 24, x->status ? 0 : x->actual);
        g_byte_array_append(h->conn->out, r, sizeof(r));
        if (data) {
            g_byte_array_append(h->conn->out, x->data, data);
        }
        z63_usbip_flush(h);
    }
    z63_usbhost_free(x);
}

void z63_usbip_submit(Z63UsbHost *h, const uint8_t *hdr,
                             uint8_t *data, uint32_t len)
{
    Z63UsbXfer *x = g_new0(Z63UsbXfer, 1);
    uint32_t dir = ldl_be_p(hdr + 12), ep = ldl_be_p(hdr + 16);

    x->seqnum = ldl_be_p(hdr + 4);
    x->control = (ep & 0x0f) == 0;
    x->len = len;
    x->data = data ? data : g_malloc0(MAX(len, 1));
    if (x->control) {
        memcpy(x->setup, hdr + 40, 8);
        x->in = x->setup[0] & 0x80;
        x->ep = 0;
    } else {
        x->in = dir == 1;
        x->ep = (ep & 0x0f) | (x->in ? 0x80 : 0);
    }
    x->done = z63_usbip_ret_submit;
    h->submits++;
    z63_usbhost_submit(h, x);
}

void z63_usbip_unlink(Z63UsbHost *h, const uint8_t *hdr)
{
    uint32_t seq = ldl_be_p(hdr + 4), victim = ldl_be_p(hdr + 20);
    uint8_t r[48] = { 0 };
    int status = 0;

    for (unsigned i = 0; i < Z63_USBHOST_PIPES && !status; i++) {
        Z63UsbXfer *x, *head = QTAILQ_FIRST(&h->pipe[i].q);

        QTAILQ_FOREACH(x, &h->pipe[i].q, link) {
            if (x->seqnum != victim || x->orphan) {
                continue;
            }
            status = -ECONNRESET;
            if (x != head || x->phase == Z63X_SETUP ||
                (x->phase == Z63X_BULK && !x->actual)) {
                /* not started on the wire: just take it away, and let
                 * whatever is behind it go */
                bool was_head = x == head;

                QTAILQ_REMOVE(&h->pipe[i].q, x, link);
                    z63_usbhost_free(x);
                if (was_head) {
                    h->pipe[i].waiting = !QTAILQ_EMPTY(&h->pipe[i].q);
                    qemu_bh_schedule(h->kick_bh);
                }
            } else {
                x->orphan = true;   /* finishes, unanswered */
            }
            break;
        }
    }
    stl_be_p(r, Z63_USBIP_RET_UNLINK);
    stl_be_p(r + 4, seq);
    stl_be_p(r + 20, (uint32_t)status);
    z63_usbip_send(h, r, sizeof(r));
}

void z63_usbip_close(Z63UsbHost *h)
{
    Z63UsbIpConn *c = h->conn;

    if (!c) {
        return;
    }
    qemu_set_fd_handler(c->fd, NULL, NULL, NULL);
    close(c->fd);
    g_byte_array_free(c->out, true);
    g_free(c->body);
    g_free(c);
    h->conn = NULL;
    for (unsigned i = 0; i < Z63_USBHOST_PIPES; i++) {
        Z63UsbXfer *x;

        QTAILQ_FOREACH(x, &h->pipe[i].q, link) {
            if (x->seqnum) {
                x->orphan = true;
            }
        }
    }
    error_report("Z63_USB: USB/IP client gone");
}

void z63_usbip_read(void *opaque)
{
    Z63UsbHost *h = opaque;
    Z63UsbIpConn *c = h->conn;

    while (c) {
        uint8_t *dst = c->state == Z63IP_DATA ? c->body + c->have
                                              : c->hdr + c->have;
        ssize_t n = recv(c->fd, dst, c->need - c->have, 0);

        if (n < 0 && (errno == EAGAIN || errno == EWOULDBLOCK)) {
            return;
        }
        if (n <= 0) {
            z63_usbip_close(h);
            return;
        }
        c->have += n;
        if (c->have < c->need) {
            continue;
        }
        c->have = 0;
        switch (c->state) {
        case Z63IP_OP: {
            uint16_t code = lduw_be_p(c->hdr + 2);

            if (code == Z63_USBIP_REQ_DEVLIST) {
                z63_usbip_devlist(h);
                c->need = 8;
            } else if (code == Z63_USBIP_REQ_IMPORT) {
                c->state = Z63IP_BUSID;
                c->need = 32;
            } else {
                error_report("Z63_USB: USB/IP op 0x%04x not understood",
                             code);
                z63_usbip_close(h);
                return;
            }
            break;
        }
        case Z63IP_BUSID:
            c->need = 48;
            c->state = Z63IP_OP;
            z63_usbip_import(h, (const char *)c->hdr);
            if (h->conn && c->state != Z63IP_URB) {
                z63_usbip_close(h);
                return;
            }
            break;
        case Z63IP_URB: {
            uint32_t cmd = ldl_be_p(c->hdr);

            c->need = 48;
            if (cmd == Z63_USBIP_CMD_SUBMIT) {
                uint32_t dir = ldl_be_p(c->hdr + 12);
                int32_t len = (int32_t)ldl_be_p(c->hdr + 24);

                if (len < 0 || len > Z63_USBHOST_MAX_LEN) {
                    error_report("Z63_USB: USB/IP transfer of %d bytes "
                                 "refused", len);
                    z63_usbip_close(h);
                    return;
                }
                if (dir == 0 && len > 0) {
                    c->body = g_malloc(len);
                    c->body_len = len;
                    c->need = len;
                    c->state = Z63IP_DATA;
                } else {
                    z63_usbip_submit(h, c->hdr, NULL, len);
                }
            } else if (cmd == Z63_USBIP_CMD_UNLINK) {
                z63_usbip_unlink(h, c->hdr);
            } else {
                error_report("Z63_USB: USB/IP command %u not understood",
                             cmd);
                z63_usbip_close(h);
                return;
            }
            break;
        }
        case Z63IP_DATA: {
            uint8_t *body = c->body;

            c->body = NULL;
            c->state = Z63IP_URB;
            c->need = 48;
            z63_usbip_submit(h, c->hdr, body, c->body_len);
            break;
        }
        }
        c = h->conn;
    }
}

void z63_usbip_accept(void *opaque)
{
    Z63UsbHost *h = opaque;
    int fd = qemu_accept(h->listen_fd, NULL, NULL);
    Z63UsbIpConn *c;

    if (fd < 0) {
        return;
    }
    if (h->conn) {
        /* one client: the camera's endpoints have one owner */
        close(fd);
        return;
    }
    qemu_set_blocking(fd, false, NULL);
    c = g_new0(Z63UsbIpConn, 1);
    c->fd = fd;
    c->need = 8;
    c->state = Z63IP_OP;
    c->out = g_byte_array_new();
    h->conn = c;
    qemu_set_fd_handler(fd, z63_usbip_read, NULL, h);
}

void z63_usbip_listen(Z63UsbHost *h, Error **errp)
{
    const char *a = h->addr;
    g_autofree char *spec = NULL;
    SocketAddress *sa;

    if (g_str_has_prefix(a, "tcp:")) {
        a += 4;
    }
    spec = a[0] == '/' || a[0] == '.' ? g_strdup_printf("unix:%s", a)
                                      : g_strdup(a);
    sa = socket_parse(spec, errp);
    if (!sa) {
        return;
    }
    if (sa->type == SOCKET_ADDRESS_TYPE_UNIX) {
        unlink(sa->u.q_unix.path);
    }
    h->listen_fd = socket_listen(sa, 1, errp);
    qapi_free_SocketAddress(sa);
    if (h->listen_fd < 0) {
        return;
    }
    qemu_set_fd_handler(h->listen_fd, z63_usbip_accept, NULL, h);
    error_report("Z63_USB: USB/IP server at %s (bus id " Z63_USBIP_BUSID
                 ")", h->addr);
}

void z63_usbhost_init(Z63UsbHost *h, Z63Dwc3 *ctl, const char *addr,
                             Error **errp)
{
    h->ctl = ctl;
    for (unsigned i = 0; i < Z63_USBHOST_PIPES; i++) {
        QTAILQ_INIT(&h->pipe[i].q);
    }
    h->reset_timer = timer_new_ns(QEMU_CLOCK_VIRTUAL,
                                  z63_usbhost_reset_tick, h);
    h->retry_timer = timer_new_ns(QEMU_CLOCK_VIRTUAL, z63_usbhost_kick, h);
    h->kick_bh = qemu_bh_new(z63_usbhost_kick, h);
    h->listen_fd = -1;
    ctl->listener.attached = z63_usbhost_attached;
    ctl->listener.detached = z63_usbhost_detached;
    ctl->listener.ep_armed = z63_usbhost_ep_armed;
    ctl->listener.opaque = h;
    if (addr && *addr) {
        h->addr = g_strdup(addr);
        z63_usbip_listen(h, errp);
    }
}
