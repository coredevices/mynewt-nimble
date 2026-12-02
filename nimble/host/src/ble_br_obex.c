/*
 * Licensed to the Apache Software Foundation (ASF) under one
 * or more contributor license agreements.  See the NOTICE file
 * distributed with this work for additional information
 * regarding copyright ownership.  The ASF licenses this file
 * to you under the Apache License, Version 2.0 (the
 * "License"); you may not use this file except in compliance
 * with the License.  You may obtain a copy of the License at
 *
 *  http://www.apache.org/licenses/LICENSE-2.0
 *
 * Unless required by applicable law or agreed to in writing,
 * software distributed under the License is distributed on an
 * "AS IS" BASIS, WITHOUT WARRANTIES OR CONDITIONS OF ANY
 * KIND, either express or implied.  See the License for the
 * specific language governing permissions and limitations
 * under the License.
 */

#include "syscfg/syscfg.h"

#if MYNEWT_VAL(BLE_BREDR_PBAP_PCE)

#include <string.h>
#include "os/os.h"
#include "ble_hs_priv.h"
#include "ble_br_priv.h"

/* Version 1.0 of the protocol */
#define BLE_BR_OBEX_VERSION 0x10

/* The smallest maximum packet length a peer may have */
#define BLE_BR_OBEX_MIN_PKT_LEN 255

/* Opcode and length; CONNECT and SETPATH have more ahead of the headers */
#define BLE_BR_OBEX_PKT_HDR_SZ     3
#define BLE_BR_OBEX_CONNECT_HDR_SZ 7
#define BLE_BR_OBEX_SETPATH_HDR_SZ 5

/* Headers with a one and a four byte value */
#define BLE_BR_OBEX_U8_HDR_SZ  2
#define BLE_BR_OBEX_U32_HDR_SZ 5

/* Encodings of a header, in the upper bits of its identifier */
#define BLE_BR_OBEX_HDR_ENC_MASK    0xc0
#define BLE_BR_OBEX_HDR_ENC_UNICODE 0x00
#define BLE_BR_OBEX_HDR_ENC_BYTES   0x40
#define BLE_BR_OBEX_HDR_ENC_U8      0x80
#define BLE_BR_OBEX_HDR_ENC_U32     0xc0

/*
 * How long the server takes to answer at most. A phone may ask its user
 * whether to allow the access before it answers CONNECT.
 */
#define BLE_BR_OBEX_CONNECT_TIMEOUT 30000
#define BLE_BR_OBEX_RSP_TIMEOUT     20000

/*
 * How long after a response that may be the one to an ABORT, or the end of
 * the object it stops, the one to the ABORT may still come.
 */
#define BLE_BR_OBEX_SETTLE_TIMEOUT 1000

/* Responses to a GET in a row that may carry nothing of the object */
#define BLE_BR_OBEX_EMPTY_RSP_MAX 16

/* Values of the headers of the single response mode */
#define BLE_BR_OBEX_SRM_ENABLE 0x01
#define BLE_BR_OBEX_SRMP_WAIT  0x01

/*
 * Single response mode of a GET: asked for in the request; then, if the
 * server agrees, either a request is waited for before more is sent, or the
 * server sends on its own, until the end or until what is on its way after
 * an ABORT is through. A response with no end of the object that comes
 * then may be the one to the ABORT, or be followed by it.
 */
#define BLE_BR_OBEX_SRM_OFF    0
#define BLE_BR_OBEX_SRM_ASKED  1
#define BLE_BR_OBEX_SRM_WAIT   2
#define BLE_BR_OBEX_SRM_STREAM 3
#define BLE_BR_OBEX_SRM_DRAIN  4
#define BLE_BR_OBEX_SRM_SETTLE 5

#define BLE_BR_OBEX_STATE_IDLE          0
#define BLE_BR_OBEX_STATE_OPENING       1
#define BLE_BR_OBEX_STATE_CONNECTING    2
#define BLE_BR_OBEX_STATE_CONNECTED     3
#define BLE_BR_OBEX_STATE_DISCONNECTING 4

static const struct ble_br_rfcomm_dlc_ops ble_br_obex_dlc_ops;

/* Makes room for a header with a length and gives where its value goes */
static uint8_t *
ble_br_obex_put(struct ble_br_obex_buf *buf, uint8_t id, uint32_t len)
{
    uint16_t room = buf->size - buf->len;
    uint8_t *p;

    if (room < BLE_BR_OBEX_PKT_HDR_SZ ||
        len > (uint32_t)(room - BLE_BR_OBEX_PKT_HDR_SZ)) {
        return NULL;
    }

    p = &buf->data[buf->len];
    p[0] = id;
    put_be16(&p[1], BLE_BR_OBEX_PKT_HDR_SZ + len);
    buf->len += BLE_BR_OBEX_PKT_HDR_SZ + len;

    return &p[BLE_BR_OBEX_PKT_HDR_SZ];
}

int
ble_br_obex_put_bytes(struct ble_br_obex_buf *buf, uint8_t id,
                      const void *data, uint16_t len)
{
    uint8_t *p;

    p = ble_br_obex_put(buf, id, len);
    if (p == NULL) {
        return BLE_HS_EMSGSIZE;
    }
    memcpy(p, data, len);

    return 0;
}

static int
ble_br_obex_put_u8(struct ble_br_obex_buf *buf, uint8_t id, uint8_t val)
{
    uint8_t *p;

    if (buf->size - buf->len < BLE_BR_OBEX_U8_HDR_SZ) {
        return BLE_HS_EMSGSIZE;
    }

    p = &buf->data[buf->len];
    p[0] = id;
    p[1] = val;
    buf->len += BLE_BR_OBEX_U8_HDR_SZ;

    return 0;
}

int
ble_br_obex_put_u32(struct ble_br_obex_buf *buf, uint8_t id, uint32_t val)
{
    uint8_t *p;

    if (buf->size - buf->len < BLE_BR_OBEX_U32_HDR_SZ) {
        return BLE_HS_EMSGSIZE;
    }

    p = &buf->data[buf->len];
    p[0] = id;
    put_be32(&p[1], val);
    buf->len += BLE_BR_OBEX_U32_HDR_SZ;

    return 0;
}

/* Takes a code point off UTF-8 text and gives how many bytes it took */
static int
ble_br_obex_utf8_get(const uint8_t *str, uint16_t len, uint32_t *cp)
{
    uint32_t min;
    uint32_t c;
    int more;
    int i;

    /* The fewest bytes a code point fits in are the ones it takes */
    c = str[0];
    if (c < 0x80) {
        min = 0;
        more = 0;
    } else if ((c & 0xe0) == 0xc0) {
        c &= 0x1f;
        min = 0x80;
        more = 1;
    } else if ((c & 0xf0) == 0xe0) {
        c &= 0x0f;
        min = 0x800;
        more = 2;
    } else if ((c & 0xf8) == 0xf0) {
        c &= 0x07;
        min = 0x10000;
        more = 3;
    } else {
        return 0;
    }

    if (more >= len) {
        return 0;
    }

    for (i = 1; i <= more; i++) {
        if ((str[i] & 0xc0) != 0x80) {
            return 0;
        }
        c = (c << 6) | (str[i] & 0x3f);
    }

    if (c < min || c > 0x10ffff || (c >= 0xd800 && c <= 0xdfff)) {
        return 0;
    }

    *cp = c;

    return 1 + more;
}

int
ble_br_obex_put_unicode(struct ble_br_obex_buf *buf, uint8_t id,
                        const char *str, uint16_t len)
{
    const uint8_t *src = (const uint8_t *)str;
    uint32_t units;
    uint32_t cp;
    uint16_t off;
    uint8_t *p;
    int n;

    /* UTF-16 code units the text takes, ahead of the terminator */
    units = 0;
    for (off = 0; off < len; off += n) {
        n = ble_br_obex_utf8_get(&src[off], len - off, &cp);
        if (n == 0) {
            return BLE_HS_EINVAL;
        }
        units += cp >= 0x10000 ? 2 : 1;
    }

    p = ble_br_obex_put(buf, id, len == 0 ? 0 : 2 * (units + 1));
    if (p == NULL) {
        return BLE_HS_EMSGSIZE;
    }
    if (len == 0) {
        return 0;
    }

    for (off = 0; off < len; off += n) {
        n = ble_br_obex_utf8_get(&src[off], len - off, &cp);
        if (cp >= 0x10000) {
            cp -= 0x10000;
            put_be16(p, 0xd800 | (cp >> 10));
            p += 2;
            cp = 0xdc00 | (cp & 0x3ff);
        }
        put_be16(p, cp);
        p += 2;
    }
    put_be16(p, 0);

    return 0;
}

int
ble_br_obex_hdr_next(const uint8_t **data, uint16_t *len, struct ble_br_obex_hdr *hdr)
{
    const uint8_t *p = *data;
    uint16_t left = *len;
    uint16_t hdr_len;
    uint8_t enc;

    if (left == 0) {
        return BLE_HS_EDONE;
    }

    memset(hdr, 0, sizeof(*hdr));
    hdr->id = p[0];
    enc = p[0] & BLE_BR_OBEX_HDR_ENC_MASK;

    switch (enc) {
    case BLE_BR_OBEX_HDR_ENC_UNICODE:
    case BLE_BR_OBEX_HDR_ENC_BYTES:
        if (left < BLE_BR_OBEX_PKT_HDR_SZ) {
            return BLE_HS_EBADDATA;
        }
        hdr_len = get_be16(&p[1]);
        if (hdr_len < BLE_BR_OBEX_PKT_HDR_SZ || hdr_len > left) {
            return BLE_HS_EBADDATA;
        }
        hdr->data = &p[BLE_BR_OBEX_PKT_HDR_SZ];
        hdr->len = hdr_len - BLE_BR_OBEX_PKT_HDR_SZ;
        if (enc == BLE_BR_OBEX_HDR_ENC_UNICODE && hdr->len % 2 != 0) {
            return BLE_HS_EBADDATA;
        }
        break;

    case BLE_BR_OBEX_HDR_ENC_U8:
        hdr_len = BLE_BR_OBEX_U8_HDR_SZ;
        if (left < hdr_len) {
            return BLE_HS_EBADDATA;
        }
        hdr->val = p[1];
        break;

    default:
        hdr_len = BLE_BR_OBEX_U32_HDR_SZ;
        if (left < hdr_len) {
            return BLE_HS_EBADDATA;
        }
        hdr->val = get_be32(&p[1]);
        break;
    }

    *data = p + hdr_len;
    *len = left - hdr_len;

    return 0;
}

int
ble_br_obex_rsp_status(uint8_t code)
{
    switch (code) {
    case BLE_BR_OBEX_RSP_SUCCESS:
        return 0;
    case BLE_BR_OBEX_RSP_BAD_REQUEST:
        return BLE_HS_EINVAL;
    case BLE_BR_OBEX_RSP_UNAUTHORIZED:
        return BLE_HS_EAUTHEN;
    case BLE_BR_OBEX_RSP_FORBIDDEN:
        return BLE_HS_EAUTHOR;
    case BLE_BR_OBEX_RSP_NOT_FOUND:
        return BLE_HS_ENOENT;
    case BLE_BR_OBEX_RSP_NOT_IMPLEMENTED:
        return BLE_HS_ENOTSUP;
    case BLE_BR_OBEX_RSP_UNAVAILABLE:
        return BLE_HS_EAGAIN;
    default:
        return BLE_HS_EREJECT;
    }
}

/* The largest packet the link carries, each way */
static uint16_t
ble_br_obex_link_max_pkt_len(const struct ble_br_obex *obex, bool tx)
{
    uint16_t len;

    len = MYNEWT_VAL(BLE_BREDR_OBEX_MAX_PKT_LEN);

#if MYNEWT_VAL(BLE_BREDR_L2CAP_ERTM)
    /* A packet is an SDU */
    if (obex->transport == BLE_BR_OBEX_TRANSPORT_L2CAP) {
        len = BLE_BR_MIN(len, tx ? ble_br_l2cap_chan_peer_mtu(obex->chan)
                                 : MYNEWT_VAL(BLE_BREDR_L2CAP_MTU));
    }
#endif

    return len;
}

void
ble_br_obex_close(struct ble_br_obex *obex)
{
    if (obex->dlc != NULL) {
        ble_br_rfcomm_disconnect(obex->dlc);
        obex->dlc = NULL;
    }
#if MYNEWT_VAL(BLE_BREDR_L2CAP_ERTM)
    if (obex->chan != NULL) {
        ble_br_l2cap_disconnect(obex->chan);
        obex->chan = NULL;
    }
#endif

    obex->state = BLE_BR_OBEX_STATE_IDLE;
    obex->op = 0;
    obex->abort = false;
    obex->held = false;
    obex->err = 0;
    obex->empty_cnt = 0;
    obex->srm = BLE_BR_OBEX_SRM_OFF;
    obex->has_conn_id = false;
    obex->tx_len = 0;
    obex->tx_off = 0;
    obex->rx_len = 0;
}

/* Drops the session and tells its owner */
static void
ble_br_obex_fail(struct ble_br_obex *obex, int status)
{
    uint8_t state = obex->state;

    ble_br_obex_close(obex);

    if (state == BLE_BR_OBEX_STATE_CONNECTED ||
        state == BLE_BR_OBEX_STATE_DISCONNECTING) {
        obex->ops->disconnected(obex, status, obex->arg);
    } else if (state != BLE_BR_OBEX_STATE_IDLE) {
        obex->ops->connected(obex, status, obex->arg);
    }
}

/*
 * Has the timer drop the session, which a request is left pending on: the
 * owner is told out of the call it is in.
 */
static void
ble_br_obex_fail_later(struct ble_br_obex *obex, int status)
{
    obex->err = status;
    obex->held = false;
    obex->exp = ble_br_hs_deadline(0);
}

/* Sends what is left of the request, as far as the credits go */
static int
ble_br_obex_tx_kick(struct ble_br_obex *obex)
{
    uint16_t chunk;
    int rc;
#if MYNEWT_VAL(BLE_BREDR_L2CAP_ERTM)
    struct os_mbuf *om;

    /* A packet is an SDU, which the channel queues */
    if (obex->transport == BLE_BR_OBEX_TRANSPORT_L2CAP) {
        if (obex->tx_off == obex->tx_len) {
            return 0;
        }

        om = ble_br_l2cap_alloc();
        if (om == NULL) {
            return BLE_HS_ENOMEM;
        }
        if (os_mbuf_append(om, obex->tx_buf, obex->tx_len) != 0) {
            os_mbuf_free_chain(om);
            return BLE_HS_ENOMEM;
        }
        rc = ble_br_l2cap_send(obex->chan, om);
        if (rc == 0) {
            obex->tx_off = obex->tx_len;
        }

        return rc;
    }
#endif

    while (obex->tx_off < obex->tx_len) {
        chunk = BLE_BR_MIN(obex->tx_len - obex->tx_off,
                           ble_br_rfcomm_dlc_mtu(obex->dlc));
        rc = ble_br_rfcomm_send(obex->dlc, &obex->tx_buf[obex->tx_off], chunk);
        if (rc == BLE_HS_EBUSY) {
            /* A frame waits for a credit: the rest goes after it */
            return 0;
        }
        if (rc != 0) {
            return rc;
        }
        obex->tx_off += chunk;
    }

    return 0;
}

/* Sends the request built in the buffer and waits for its response */
static int
ble_br_obex_tx(struct ble_br_obex *obex, uint16_t len, uint32_t timeout)
{
    int rc;

    put_be16(&obex->tx_buf[1], len);
    obex->tx_len = len;
    obex->tx_off = 0;

    rc = ble_br_obex_tx_kick(obex);
    if (rc != 0 && obex->tx_off == 0) {
        obex->tx_len = 0;
        return rc;
    }

    obex->op = obex->tx_buf[0];
    obex->exp = ble_br_hs_deadline(timeout);

    /* The server cannot tell where the next packet starts after a part of one */
    if (rc != 0) {
        ble_br_obex_fail_later(obex, rc);
    }

    return 0;
}

/* Starts a request in the buffer and gives the room left for its headers */
static void
ble_br_obex_req_init(struct ble_br_obex *obex, uint8_t opcode, uint16_t hdr_sz,
                     struct ble_br_obex_buf *buf)
{
    obex->tx_buf[0] = opcode;

    buf->data = &obex->tx_buf[hdr_sz];
    buf->size = BLE_BR_MIN(ble_br_obex_link_max_pkt_len(obex, true),
                           obex->peer_max_pkt_len) -
                hdr_sz;
    buf->len = 0;

    /* Fits in the smallest packet there is */
    if (obex->has_conn_id) {
        ble_br_obex_put_u32(buf, BLE_BR_OBEX_HDR_CONN_ID, obex->conn_id);
    }
}

/* Sends a request that takes no headers of its own */
static int
ble_br_obex_simple_tx(struct ble_br_obex *obex, uint8_t opcode)
{
    struct ble_br_obex_buf buf;

    ble_br_obex_req_init(obex, opcode, BLE_BR_OBEX_PKT_HDR_SZ, &buf);

    return ble_br_obex_tx(obex, BLE_BR_OBEX_PKT_HDR_SZ + buf.len,
                          BLE_BR_OBEX_RSP_TIMEOUT);
}

/* Asks for the next part of the object of the GET in course */
static int
ble_br_obex_get_next_tx(struct ble_br_obex *obex)
{
    struct ble_br_obex_buf buf;

    ble_br_obex_req_init(obex, BLE_BR_OBEX_OP_GET, BLE_BR_OBEX_PKT_HDR_SZ, &buf);

    /* The server keeps waiting for a request after this one; it fits */
    if (obex->manual && obex->srm != BLE_BR_OBEX_SRM_OFF) {
        ble_br_obex_put_u8(&buf, BLE_BR_OBEX_HDR_SRMP, BLE_BR_OBEX_SRMP_WAIT);
    }

    return ble_br_obex_tx(obex, BLE_BR_OBEX_PKT_HDR_SZ + buf.len,
                          BLE_BR_OBEX_RSP_TIMEOUT);
}

static int
ble_br_obex_connect_tx(struct ble_br_obex *obex)
{
    struct ble_br_obex_buf buf;
    int rc;

    obex->has_conn_id = false;
    obex->peer_max_pkt_len = BLE_BR_OBEX_MIN_PKT_LEN;
    ble_br_obex_req_init(obex, BLE_BR_OBEX_OP_CONNECT,
                         BLE_BR_OBEX_CONNECT_HDR_SZ, &buf);

    obex->tx_buf[3] = BLE_BR_OBEX_VERSION;
    obex->tx_buf[4] = 0;
    put_be16(&obex->tx_buf[5], ble_br_obex_link_max_pkt_len(obex, false));

    rc = ble_br_obex_put_bytes(&buf, BLE_BR_OBEX_HDR_TARGET, obex->target,
                               obex->target_len);
    if (rc == 0 && obex->app_params_len != 0) {
        rc = ble_br_obex_put_bytes(&buf, BLE_BR_OBEX_HDR_APP_PARAMS,
                                   obex->app_params, obex->app_params_len);
    }
    if (rc != 0) {
        return rc;
    }

    return ble_br_obex_tx(obex, BLE_BR_OBEX_CONNECT_HDR_SZ + buf.len,
                          BLE_BR_OBEX_CONNECT_TIMEOUT);
}

int
ble_br_obex_req_begin(struct ble_br_obex *obex, uint8_t opcode, uint8_t flags,
                      struct ble_br_obex_buf *buf)
{
    if (obex->state != BLE_BR_OBEX_STATE_CONNECTED) {
        return BLE_HS_ENOTCONN;
    }
    if (obex->op != 0) {
        return BLE_HS_EBUSY;
    }

    switch (opcode) {
    case BLE_BR_OBEX_OP_GET:
        ble_br_obex_req_init(obex, opcode, BLE_BR_OBEX_PKT_HDR_SZ, buf);

        /*
         * The first request asks for the single response mode, and for the
         * server to wait for the next one if the owner is to ask for it;
         * they fit.
         */
        obex->srm = BLE_BR_OBEX_SRM_OFF;
        obex->empty_cnt = 0;
        if (obex->transport == BLE_BR_OBEX_TRANSPORT_L2CAP) {
            ble_br_obex_put_u8(buf, BLE_BR_OBEX_HDR_SRM, BLE_BR_OBEX_SRM_ENABLE);
            if (obex->manual) {
                ble_br_obex_put_u8(buf, BLE_BR_OBEX_HDR_SRMP, BLE_BR_OBEX_SRMP_WAIT);
            }
            obex->srm = BLE_BR_OBEX_SRM_ASKED;
        }
        break;

    case BLE_BR_OBEX_OP_SETPATH:
        ble_br_obex_req_init(obex, opcode, BLE_BR_OBEX_SETPATH_HDR_SZ, buf);
        obex->tx_buf[3] = flags;
        obex->tx_buf[4] = 0;
        break;

    default:
        return BLE_HS_EINVAL;
    }

    return 0;
}

int
ble_br_obex_req_send(struct ble_br_obex *obex, const struct ble_br_obex_buf *buf)
{
    if (obex->state != BLE_BR_OBEX_STATE_CONNECTED) {
        return BLE_HS_ENOTCONN;
    }
    if (obex->op != 0) {
        return BLE_HS_EBUSY;
    }

    return ble_br_obex_tx(obex, (buf->data - obex->tx_buf) + buf->len,
                          BLE_BR_OBEX_RSP_TIMEOUT);
}

int
ble_br_obex_abort(struct ble_br_obex *obex)
{
    int rc;

    if (obex->state != BLE_BR_OBEX_STATE_CONNECTED || obex->op != BLE_BR_OBEX_OP_GET) {
        return BLE_HS_EINVAL;
    }

    /* Sent in place of the next request, once the server answers */
    obex->abort = true;

    if (obex->held) {
        /* The server waits for the request the owner did not ask for */
        obex->held = false;
        rc = ble_br_obex_simple_tx(obex, BLE_BR_OBEX_OP_ABORT);
        if (rc != 0) {
            ble_br_obex_fail_later(obex, rc);
        }
    } else if (obex->srm == BLE_BR_OBEX_SRM_STREAM &&
               ble_br_obex_simple_tx(obex, BLE_BR_OBEX_OP_ABORT) == 0) {
        /* A server that sends on its own waits for no request: it is told now */
        obex->srm = BLE_BR_OBEX_SRM_DRAIN;
    }

    return 0;
}

void
ble_br_obex_set_flow_control(struct ble_br_obex *obex, bool manual)
{
    obex->manual = manual;
}

int
ble_br_obex_next(struct ble_br_obex *obex)
{
    int rc;

    if (obex->state != BLE_BR_OBEX_STATE_CONNECTED || !obex->held) {
        return BLE_HS_EINVAL;
    }

    obex->held = false;
    rc = ble_br_obex_get_next_tx(obex);
    if (rc != 0) {
        ble_br_obex_fail_later(obex, rc);
    }

    return 0;
}

int
ble_br_obex_disconnect(struct ble_br_obex *obex)
{
    int rc;

    if (obex->state != BLE_BR_OBEX_STATE_CONNECTED) {
        return BLE_HS_ENOTCONN;
    }
    if (obex->op != 0) {
        return BLE_HS_EBUSY;
    }

    rc = ble_br_obex_simple_tx(obex, BLE_BR_OBEX_OP_DISCONNECT);
    if (rc == 0) {
        obex->state = BLE_BR_OBEX_STATE_DISCONNECTING;
    }

    return rc;
}

static bool
ble_br_obex_hdrs_valid(const uint8_t *hdrs, uint16_t len)
{
    struct ble_br_obex_hdr hdr;
    int rc;

    do {
        rc = ble_br_obex_hdr_next(&hdrs, &len, &hdr);
    } while (rc == 0);

    return rc == BLE_HS_EDONE;
}

static bool
ble_br_obex_hdrs_have(const uint8_t *hdrs, uint16_t len, uint8_t id)
{
    struct ble_br_obex_hdr hdr;

    while (ble_br_obex_hdr_next(&hdrs, &len, &hdr) == 0) {
        if (hdr.id == id) {
            return true;
        }
    }

    return false;
}

/* Whether a response carries a part of the object */
static bool
ble_br_obex_hdrs_have_body(const uint8_t *hdrs, uint16_t len)
{
    struct ble_br_obex_hdr hdr;

    while (ble_br_obex_hdr_next(&hdrs, &len, &hdr) == 0) {
        if ((hdr.id == BLE_BR_OBEX_HDR_BODY || hdr.id == BLE_BR_OBEX_HDR_END_OF_BODY) &&
            hdr.len != 0) {
            return true;
        }
    }

    return false;
}

/*
 * Takes what a response to GET tells of the single response mode. True if
 * the server sends the next response with no request for it.
 */
static bool
ble_br_obex_srm_rx(struct ble_br_obex *obex, const uint8_t *hdrs, uint16_t len)
{
    struct ble_br_obex_hdr hdr;
    bool enable;
    bool wait;

    enable = false;
    wait = false;
    while (ble_br_obex_hdr_next(&hdrs, &len, &hdr) == 0) {
        if (hdr.id == BLE_BR_OBEX_HDR_SRM && hdr.val == BLE_BR_OBEX_SRM_ENABLE) {
            enable = true;
        } else if (hdr.id == BLE_BR_OBEX_HDR_SRMP && hdr.val == BLE_BR_OBEX_SRMP_WAIT) {
            wait = true;
        }
    }

    switch (obex->srm) {
    case BLE_BR_OBEX_SRM_ASKED:
        /* The server agrees in its first response, or not at all */
        if (!enable) {
            obex->srm = BLE_BR_OBEX_SRM_OFF;
            break;
        }
        /* Fall through */

    case BLE_BR_OBEX_SRM_WAIT:
        /*
         * The server may ask for a request from its first response on,
         * until one in which it does not; the owner that asks for each
         * part has the server wait for all of them.
         */
        obex->srm = wait || obex->manual ? BLE_BR_OBEX_SRM_WAIT : BLE_BR_OBEX_SRM_STREAM;
        break;

    default:
        break;
    }

    return obex->srm == BLE_BR_OBEX_SRM_STREAM;
}

static void
ble_br_obex_rx_connect_rsp(struct ble_br_obex *obex, uint8_t code,
                           const uint8_t *data, uint16_t len)
{
    struct ble_br_obex_hdr hdr;
    uint16_t max_pkt_len;

    obex->connect_code = code;

    if (code != BLE_BR_OBEX_RSP_SUCCESS) {
        ble_br_obex_fail(obex, ble_br_obex_rsp_status(code));
        return;
    }

    /* Version, flags and maximum packet length, then the headers */
    if (len < BLE_BR_OBEX_CONNECT_HDR_SZ - BLE_BR_OBEX_PKT_HDR_SZ) {
        ble_br_obex_fail(obex, BLE_HS_EBADDATA);
        return;
    }
    max_pkt_len = get_be16(&data[2]);
    data += BLE_BR_OBEX_CONNECT_HDR_SZ - BLE_BR_OBEX_PKT_HDR_SZ;
    len -= BLE_BR_OBEX_CONNECT_HDR_SZ - BLE_BR_OBEX_PKT_HDR_SZ;

    if (max_pkt_len < BLE_BR_OBEX_MIN_PKT_LEN || !ble_br_obex_hdrs_valid(data, len)) {
        ble_br_obex_fail(obex, BLE_HS_EBADDATA);
        return;
    }

    while (ble_br_obex_hdr_next(&data, &len, &hdr) == 0) {
        if (hdr.id == BLE_BR_OBEX_HDR_CONN_ID) {
            obex->has_conn_id = true;
            obex->conn_id = hdr.val;
        }
    }

    obex->peer_max_pkt_len = max_pkt_len;
    obex->state = BLE_BR_OBEX_STATE_CONNECTED;
    obex->op = 0;

    obex->ops->connected(obex, 0, obex->arg);
}

/* Takes the response in the buffer, which is as long as it says */
static void
ble_br_obex_rx_rsp(struct ble_br_obex *obex, uint16_t len)
{
    const uint8_t *hdrs = &obex->rx_buf[BLE_BR_OBEX_PKT_HDR_SZ];
    uint16_t hdrs_len = len - BLE_BR_OBEX_PKT_HDR_SZ;
    uint8_t code = obex->rx_buf[0];
    uint8_t op = obex->op;
    bool stream;
    int rc;

    /* The server answers what it did not get all of: it is out of step */
    if (obex->tx_off != obex->tx_len) {
        ble_br_obex_fail(obex, BLE_HS_EBADDATA);
        return;
    }

    switch (op) {
    case BLE_BR_OBEX_OP_CONNECT:
        ble_br_obex_rx_connect_rsp(obex, code, hdrs, hdrs_len);
        return;

    case BLE_BR_OBEX_OP_DISCONNECT:
        ble_br_obex_fail(obex, BLE_HS_EDONE);
        return;

    case BLE_BR_OBEX_OP_GET:
    case BLE_BR_OBEX_OP_SETPATH:
    case BLE_BR_OBEX_OP_ABORT:
        break;

    default:
        /* Nothing was asked */
        ble_br_obex_fail(obex, BLE_HS_EBADDATA);
        return;
    }

    if (!ble_br_obex_hdrs_valid(hdrs, hdrs_len)) {
        ble_br_obex_fail(obex, BLE_HS_EBADDATA);
        return;
    }

    /* A server that keeps answering with nothing of the object is let go */
    if (code == BLE_BR_OBEX_RSP_CONTINUE &&
        (op == BLE_BR_OBEX_OP_GET || obex->srm == BLE_BR_OBEX_SRM_DRAIN)) {
        if (ble_br_obex_hdrs_have_body(hdrs, hdrs_len)) {
            obex->empty_cnt = 0;
        } else if (++obex->empty_cnt > BLE_BR_OBEX_EMPTY_RSP_MAX) {
            ble_br_obex_fail(obex, BLE_HS_EBADDATA);
            return;
        }
    }

    /* What the server sent of the object before it got the ABORT is dropped:
     * more of it, or its end, which is not the response to the ABORT.
     */
    if (op == BLE_BR_OBEX_OP_ABORT && obex->srm == BLE_BR_OBEX_SRM_DRAIN) {
        if (code == BLE_BR_OBEX_RSP_CONTINUE) {
            obex->exp = ble_br_hs_deadline(BLE_BR_OBEX_RSP_TIMEOUT);
            return;
        }
        if (code == BLE_BR_OBEX_RSP_SUCCESS) {
            if (ble_br_obex_hdrs_have(hdrs, hdrs_len, BLE_BR_OBEX_HDR_END_OF_BODY)) {
                obex->srm = BLE_BR_OBEX_SRM_OFF;
                obex->exp = ble_br_hs_deadline(BLE_BR_OBEX_RSP_TIMEOUT);
            } else {
                /*
                 * The response to the ABORT, or an object that ends with no
                 * end: no request goes out until it is known which.
                 */
                obex->srm = BLE_BR_OBEX_SRM_SETTLE;
                obex->exp = ble_br_hs_deadline(BLE_BR_OBEX_SETTLE_TIMEOUT);
            }
            return;
        }
    }

    if (op == BLE_BR_OBEX_OP_ABORT && code != BLE_BR_OBEX_RSP_SUCCESS) {
        /* The server is in a state that is not known anymore */
        ble_br_obex_fail(obex, ble_br_obex_rsp_status(code));
        return;
    }

    if (op != BLE_BR_OBEX_OP_GET || code != BLE_BR_OBEX_RSP_CONTINUE) {
        obex->op = 0;
        obex->abort = false;
        obex->srm = BLE_BR_OBEX_SRM_OFF;
        obex->ops->response(obex, code, hdrs, hdrs_len, obex->arg);
        return;
    }

    stream = ble_br_obex_srm_rx(obex, hdrs, hdrs_len);

    /* What comes after the request to stop is of no use */
    if (!obex->abort) {
        obex->held = obex->manual;
        obex->ops->response(obex, code, hdrs, hdrs_len, obex->arg);

        /* The owner may have closed the session, or stopped the request */
        if (obex->state != BLE_BR_OBEX_STATE_CONNECTED ||
            obex->op != BLE_BR_OBEX_OP_GET) {
            return;
        }

        /* The owner asked for the next part, or does when it wants it */
        if (obex->manual) {
            return;
        }
    }

    /* The server sends the next part on its own, in time */
    if (stream && !obex->abort) {
        obex->exp = ble_br_hs_deadline(BLE_BR_OBEX_RSP_TIMEOUT);
        return;
    }

    if (obex->abort) {
        rc = ble_br_obex_simple_tx(obex, BLE_BR_OBEX_OP_ABORT);
    } else {
        rc = ble_br_obex_get_next_tx(obex);
    }
    if (rc != 0) {
        ble_br_obex_fail(obex, rc);
    } else if (stream) {
        /* More of the object may be on its way ahead of the answer */
        obex->srm = BLE_BR_OBEX_SRM_DRAIN;
    }
}

static void
ble_br_obex_dlc_connected(struct ble_br_rfcomm_dlc *dlc, int status, void *arg)
{
    struct ble_br_obex *obex = arg;

    if (status != 0) {
        obex->dlc = NULL;
        ble_br_obex_fail(obex, status);
        return;
    }

    obex->dlc = dlc;
    obex->state = BLE_BR_OBEX_STATE_CONNECTING;
    obex->rx_len = 0;

    status = ble_br_obex_connect_tx(obex);
    if (status != 0) {
        ble_br_obex_fail(obex, status);
    }
}

static void
ble_br_obex_dlc_disconnected(struct ble_br_rfcomm_dlc *dlc, void *arg)
{
    struct ble_br_obex *obex = arg;

    obex->dlc = NULL;
    ble_br_obex_fail(obex, BLE_HS_ENOTCONN);
}

/*
 * Whether the server has something to answer. What it sends otherwise
 * tells it is out of step, and must not go over a response the owner still
 * holds.
 */
static bool
ble_br_obex_rx_expected(const struct ble_br_obex *obex)
{
    return obex->op != 0 && !obex->held;
}

/* Reassembles the responses, which come in any number of frames */
static void
ble_br_obex_dlc_recv(struct ble_br_rfcomm_dlc *dlc, const uint8_t *data,
                     uint16_t len, void *arg)
{
    struct ble_br_obex *obex = arg;
    uint16_t pkt_len;
    uint16_t chunk;

    /* A response may end the session */
    while (len > 0 && obex->dlc == dlc && obex->state >= BLE_BR_OBEX_STATE_CONNECTING) {
        if (!ble_br_obex_rx_expected(obex)) {
            ble_br_obex_fail(obex, BLE_HS_EBADDATA);
            return;
        }

        /* The first bytes of a packet tell how long it is */
        if (obex->rx_len < BLE_BR_OBEX_PKT_HDR_SZ) {
            chunk = BLE_BR_OBEX_PKT_HDR_SZ - obex->rx_len;
        } else {
            chunk = get_be16(&obex->rx_buf[1]) - obex->rx_len;
        }
        chunk = BLE_BR_MIN(chunk, len);

        memcpy(&obex->rx_buf[obex->rx_len], data, chunk);
        obex->rx_len += chunk;
        data += chunk;
        len -= chunk;

        if (obex->rx_len < BLE_BR_OBEX_PKT_HDR_SZ) {
            break;
        }

        pkt_len = get_be16(&obex->rx_buf[1]);
        if (pkt_len < BLE_BR_OBEX_PKT_HDR_SZ || pkt_len > sizeof(obex->rx_buf)) {
            ble_br_obex_fail(obex, BLE_HS_EBADDATA);
            return;
        }

        if (obex->rx_len == pkt_len) {
            obex->rx_len = 0;
            ble_br_obex_rx_rsp(obex, pkt_len);
        }
    }
}

static void
ble_br_obex_dlc_sent(struct ble_br_rfcomm_dlc *dlc, void *arg)
{
    struct ble_br_obex *obex = arg;
    int rc;

    rc = ble_br_obex_tx_kick(obex);
    if (rc != 0) {
        ble_br_obex_fail(obex, rc);
    }
}

static const struct ble_br_rfcomm_dlc_ops ble_br_obex_dlc_ops = {
    .connected = ble_br_obex_dlc_connected,
    .disconnected = ble_br_obex_dlc_disconnected,
    .recv = ble_br_obex_dlc_recv,
    .sent = ble_br_obex_dlc_sent,
};

#if MYNEWT_VAL(BLE_BREDR_L2CAP_ERTM)
static void
ble_br_obex_chan_connected(struct ble_br_l2cap_chan *chan, int status, void *arg)
{
    struct ble_br_obex *obex = arg;

    if (status != 0) {
        obex->chan = NULL;
        obex->open_failed = true;
        ble_br_obex_fail(obex, status);
        return;
    }

    obex->chan = chan;

    /* A channel that takes less than the smallest packet is of no use */
    if (ble_br_l2cap_chan_peer_mtu(chan) < BLE_BR_OBEX_MIN_PKT_LEN) {
        obex->open_failed = true;
        ble_br_obex_fail(obex, BLE_HS_EMSGSIZE);
        return;
    }

    obex->state = BLE_BR_OBEX_STATE_CONNECTING;

    status = ble_br_obex_connect_tx(obex);
    if (status != 0) {
        ble_br_obex_fail(obex, status);
    }
}

static void
ble_br_obex_chan_disconnected(struct ble_br_l2cap_chan *chan, void *arg)
{
    struct ble_br_obex *obex = arg;

    obex->chan = NULL;
    ble_br_obex_fail(obex, BLE_HS_ENOTCONN);
}

/* Takes a response, which is an SDU */
static void
ble_br_obex_chan_recv(struct ble_br_l2cap_chan *chan, struct os_mbuf *om, void *arg)
{
    struct ble_br_obex *obex = arg;
    uint16_t len;

    len = OS_MBUF_PKTLEN(om);
    if (!ble_br_obex_rx_expected(obex) || len < BLE_BR_OBEX_PKT_HDR_SZ ||
        len > sizeof(obex->rx_buf)) {
        ble_br_obex_fail(obex, BLE_HS_EBADDATA);
        return;
    }

    os_mbuf_copydata(om, 0, len, obex->rx_buf);
    if (get_be16(&obex->rx_buf[1]) != len) {
        ble_br_obex_fail(obex, BLE_HS_EBADDATA);
        return;
    }

    ble_br_obex_rx_rsp(obex, len);
}

static const struct ble_br_l2cap_chan_ops ble_br_obex_chan_ops = {
    .connected = ble_br_obex_chan_connected,
    .disconnected = ble_br_obex_chan_disconnected,
    .recv = ble_br_obex_chan_recv,
};
#endif

/* Gets a session that has no link ready for one */
static int
ble_br_obex_connect_init(struct ble_br_obex *obex, uint8_t transport,
                         const uint8_t *target, uint8_t target_len)
{
    if (obex->state != BLE_BR_OBEX_STATE_IDLE) {
        return BLE_HS_EALREADY;
    }

    obex->transport = transport;
    obex->target = target;
    obex->target_len = target_len;
    obex->connect_code = 0;
    obex->open_failed = false;

    return 0;
}

int
ble_br_obex_connect(struct ble_br_obex *obex, uint16_t conn_handle,
                    uint8_t channel, const uint8_t *target, uint8_t target_len)
{
    int rc;

    rc = ble_br_obex_connect_init(obex, BLE_BR_OBEX_TRANSPORT_RFCOMM, target,
                                  target_len);
    if (rc != 0) {
        return rc;
    }

    rc = ble_br_rfcomm_connect(conn_handle, channel, &ble_br_obex_dlc_ops,
                               obex, &obex->dlc);
    if (rc != 0) {
        obex->dlc = NULL;
        return rc;
    }

    obex->state = BLE_BR_OBEX_STATE_OPENING;

    return 0;
}

int
ble_br_obex_connect_l2cap(struct ble_br_obex *obex, uint16_t conn_handle,
                          uint16_t psm, const uint8_t *target, uint8_t target_len)
{
#if MYNEWT_VAL(BLE_BREDR_L2CAP_ERTM)
    int rc;

    rc = ble_br_obex_connect_init(obex, BLE_BR_OBEX_TRANSPORT_L2CAP, target, target_len);
    if (rc != 0) {
        return rc;
    }

    /* The session needs a link that loses nothing */
    rc = ble_br_l2cap_connect(conn_handle, psm, BLE_BR_L2CAP_MODE_ERTM_MANDATORY,
                              &ble_br_obex_chan_ops, obex, &obex->chan);
    if (rc != 0) {
        obex->chan = NULL;
        obex->transport = BLE_BR_OBEX_TRANSPORT_RFCOMM;
        return rc;
    }

    obex->state = BLE_BR_OBEX_STATE_OPENING;

    return 0;
#else
    return BLE_HS_ENOTSUP;
#endif
}

void
ble_br_obex_set_app_params(struct ble_br_obex *obex, const uint8_t *params, uint8_t len)
{
    obex->app_params = params;
    obex->app_params_len = len;
}

/* A server that stopped answering is let go */
void
ble_br_obex_timer(struct ble_br_obex *obex, ble_npl_time_t now, int32_t *ticks)
{
    /* The owner takes the time it needs before it asks for more */
    if (obex->op == 0 || obex->held || !ble_br_hs_expired(obex->exp, now, ticks)) {
        return;
    }

    if (obex->err != 0) {
        ble_br_obex_fail(obex, obex->err);
    } else if (obex->op == BLE_BR_OBEX_OP_ABORT && obex->srm == BLE_BR_OBEX_SRM_SETTLE) {
        /* Nothing followed: it was the response to the ABORT */
        obex->op = 0;
        obex->abort = false;
        obex->srm = BLE_BR_OBEX_SRM_OFF;
        obex->ops->response(obex, BLE_BR_OBEX_RSP_SUCCESS, obex->rx_buf, 0, obex->arg);
    } else {
        ble_br_obex_fail(obex, BLE_HS_ETIMEOUT);
    }
}

void
ble_br_obex_init(struct ble_br_obex *obex, const struct ble_br_obex_ops *ops, void *arg)
{
    memset(obex, 0, sizeof(*obex));
    obex->ops = ops;
    obex->arg = arg;
}

#endif
