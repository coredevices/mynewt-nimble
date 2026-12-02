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

#if MYNEWT_VAL(BLE_BREDR)

#include <string.h>
#include "os/os.h"
#include "ble_hs_priv.h"
#include "ble_br_priv.h"
#include "ble_br_l2cap_priv.h"

/*
 * Basic mode and, in ble_br_l2cap_ertm.c, enhanced retransmission mode with
 * the 16-bit control field: no streaming, no extended window.
 */

#define BLE_BR_L2CAP_CID_SIG     0x0001
#define BLE_BR_L2CAP_CID_DYN_MIN 0x0040
#define BLE_BR_L2CAP_CID_DYN_MAX 0xffff

#define BLE_BR_L2CAP_MTU_MIN     48
#define BLE_BR_L2CAP_MTU_DEFAULT 672
#define BLE_BR_L2CAP_SIG_MTU     128

/* How long a request waits for its response, and for a pending one */
#define BLE_BR_L2CAP_RTX_TIMEOUT  30000
#define BLE_BR_L2CAP_ERTX_TIMEOUT 60000

#define BLE_BR_L2CAP_SIG_CMD_REJECT  0x01
#define BLE_BR_L2CAP_SIG_CONN_REQ    0x02
#define BLE_BR_L2CAP_SIG_CONN_RSP    0x03
#define BLE_BR_L2CAP_SIG_CONFIG_REQ  0x04
#define BLE_BR_L2CAP_SIG_CONFIG_RSP  0x05
#define BLE_BR_L2CAP_SIG_DISCONN_REQ 0x06
#define BLE_BR_L2CAP_SIG_DISCONN_RSP 0x07
#define BLE_BR_L2CAP_SIG_ECHO_REQ    0x08
#define BLE_BR_L2CAP_SIG_ECHO_RSP    0x09
#define BLE_BR_L2CAP_SIG_INFO_REQ    0x0a
#define BLE_BR_L2CAP_SIG_INFO_RSP    0x0b

#define BLE_BR_L2CAP_REJECT_NOT_UNDERSTOOD 0x0000
#define BLE_BR_L2CAP_REJECT_MTU_EXCEEDED   0x0001
#define BLE_BR_L2CAP_REJECT_INVALID_CID    0x0002

#define BLE_BR_L2CAP_CONN_SUCCESS        0x0000
#define BLE_BR_L2CAP_CONN_PENDING        0x0001
#define BLE_BR_L2CAP_CONN_PSM_NOT_SUPP   0x0002
#define BLE_BR_L2CAP_CONN_SECURITY_BLOCK 0x0003
#define BLE_BR_L2CAP_CONN_NO_RESOURCES   0x0004
#define BLE_BR_L2CAP_CONN_INVALID_SCID   0x0006
#define BLE_BR_L2CAP_CONN_SCID_IN_USE    0x0007

#define BLE_BR_L2CAP_CONN_STATUS_AUTHEN 0x0001

#define BLE_BR_L2CAP_CONFIG_SUCCESS      0x0000
#define BLE_BR_L2CAP_CONFIG_UNACCEPTABLE 0x0001
#define BLE_BR_L2CAP_CONFIG_REJECTED     0x0002
#define BLE_BR_L2CAP_CONFIG_UNKNOWN_OPTS 0x0003
#define BLE_BR_L2CAP_CONFIG_PENDING      0x0004

/* Times the host asks again after the peer refused what it asked for */
#define BLE_BR_L2CAP_CONFIG_RETRIES 2

#define BLE_BR_L2CAP_CONFIG_F_CONTINUATION 0x0001

#define BLE_BR_L2CAP_OPT_MTU           0x01
#define BLE_BR_L2CAP_OPT_FLUSH_TIMEOUT 0x02
#define BLE_BR_L2CAP_OPT_QOS           0x03
#define BLE_BR_L2CAP_OPT_RFC           0x04
#define BLE_BR_L2CAP_OPT_FCS           0x05
#define BLE_BR_L2CAP_OPT_HINT          0x80
#define BLE_BR_L2CAP_OPT_MTU_LEN       2
#define BLE_BR_L2CAP_OPT_RFC_LEN       9
#define BLE_BR_L2CAP_OPT_FCS_LEN       1
#define BLE_BR_L2CAP_RFC_MODE_BASIC    0x00
#define BLE_BR_L2CAP_RFC_MODE_ERTM     0x03
#define BLE_BR_L2CAP_FCS_NONE          0x00

/* An option with its type and its length */
#define BLE_BR_L2CAP_OPT_SZ(len) (2 + (len))

#define BLE_BR_L2CAP_INFO_EXT_FEATURES 0x0002
#define BLE_BR_L2CAP_INFO_FIXED_CHANS  0x0003
#define BLE_BR_L2CAP_INFO_SUCCESS      0x0000
#define BLE_BR_L2CAP_INFO_NOT_SUPP     0x0001
#define BLE_BR_L2CAP_FEAT_ERTM         0x00000008
#define BLE_BR_L2CAP_FEAT_FCS          0x00000020
#define BLE_BR_L2CAP_FEAT_FIXED_CHANS  0x00000080
#define BLE_BR_L2CAP_FIXED_CHAN_SIG    0x02

struct ble_br_l2cap_sig_hdr {
    uint8_t code;
    uint8_t ident;
    uint16_t len;
} __attribute__((packed));

struct ble_br_l2cap_conn_req {
    uint16_t psm;
    uint16_t scid;
} __attribute__((packed));

struct ble_br_l2cap_conn_rsp {
    uint16_t dcid;
    uint16_t scid;
    uint16_t result;
    uint16_t status;
} __attribute__((packed));

struct ble_br_l2cap_config_req {
    uint16_t dcid;
    uint16_t flags;
} __attribute__((packed));

struct ble_br_l2cap_config_rsp {
    uint16_t scid;
    uint16_t flags;
    uint16_t result;
} __attribute__((packed));

struct ble_br_l2cap_disconn {
    uint16_t dcid;
    uint16_t scid;
} __attribute__((packed));

/* Whether the peer was asked for its extended features, and answered */
#define BLE_BR_L2CAP_INFO_NONE    0
#define BLE_BR_L2CAP_INFO_PENDING 1
#define BLE_BR_L2CAP_INFO_DONE    2

/* The largest PDU a channel takes */
#if MYNEWT_VAL(BLE_BREDR_L2CAP_ERTM)
#define BLE_BR_L2CAP_RX_MAX                                                   \
    (MYNEWT_VAL(BLE_BREDR_L2CAP_MTU) + BLE_BR_L2CAP_ERTM_OVERHEAD)
#else
#define BLE_BR_L2CAP_RX_MAX MYNEWT_VAL(BLE_BREDR_L2CAP_MTU)
#endif

static struct ble_br_l2cap_chan ble_br_l2cap_chans[MYNEWT_VAL(BLE_BREDR_L2CAP_MAX_CHANS)];
/* The channel ID the next channel gets, if no channel has it */
static uint16_t ble_br_l2cap_next_cid;

static SLIST_HEAD(, ble_br_l2cap_server)
ble_br_l2cap_servers;

struct os_mbuf *
ble_br_l2cap_alloc(void)
{
    return ble_hs_mbuf_l2cap_pkt();
}

int
ble_br_l2cap_tx(struct ble_br_conn *conn, uint16_t cid, struct os_mbuf *om)
{
    om = ble_l2cap_prepend_hdr(om, cid, OS_MBUF_PKTLEN(om));
    if (om == NULL) {
        return BLE_HS_ENOMEM;
    }

    return ble_br_hs_acl_tx(conn, om);
}

static int
ble_br_l2cap_sig_tx(struct ble_br_conn *conn, uint8_t code, uint8_t ident,
                    const void *data, uint16_t len)
{
    struct ble_br_l2cap_sig_hdr hdr;
    struct os_mbuf *om;

    om = ble_br_l2cap_alloc();
    if (om == NULL) {
        return BLE_HS_ENOMEM;
    }

    hdr.code = code;
    hdr.ident = ident;
    hdr.len = htole16(len);

    if (os_mbuf_append(om, &hdr, sizeof(hdr)) != 0 ||
        os_mbuf_append(om, data, len) != 0) {
        os_mbuf_free_chain(om);
        return BLE_HS_ENOMEM;
    }

    return ble_br_l2cap_tx(conn, BLE_BR_L2CAP_CID_SIG, om);
}

/*
 * Rejects a command. What goes with the reason: the signalling MTU of the
 * host, or the channel IDs the command named, the one of the host first.
 */
static void
ble_br_l2cap_reject_tx(struct ble_br_conn *conn, uint8_t ident, uint16_t reason,
                       uint16_t data0, uint16_t data1)
{
    uint8_t cmd[6];
    uint16_t len;

    put_le16(cmd + 0, reason);
    put_le16(cmd + 2, data0);
    put_le16(cmd + 4, data1);

    switch (reason) {
    case BLE_BR_L2CAP_REJECT_MTU_EXCEEDED:
        len = 4;
        break;

    case BLE_BR_L2CAP_REJECT_INVALID_CID:
        len = 6;
        break;

    default:
        len = 2;
        break;
    }

    ble_br_l2cap_sig_tx(conn, BLE_BR_L2CAP_SIG_CMD_REJECT, ident, cmd, len);
}

static uint8_t
ble_br_l2cap_next_ident(struct ble_br_conn *conn)
{
    if (++conn->sig_ident == 0) {
        conn->sig_ident = 1;
    }

    return conn->sig_ident;
}

static void
ble_br_l2cap_chan_free(struct ble_br_l2cap_chan *chan)
{
#if MYNEWT_VAL(BLE_BREDR_L2CAP_ERTM)
    if (chan->ertm != NULL) {
        ble_br_l2cap_ertm_free(chan->ertm);
        chan->ertm = NULL;
    }
#endif

    chan->conn = NULL;
}

/* Takes the mode the owner asks for, if there is what it needs */
static int
ble_br_l2cap_chan_set_mode(struct ble_br_l2cap_chan *chan, uint8_t mode)
{
    chan->mode = BLE_BR_L2CAP_MODE_BASIC;

    if ((mode & BLE_BR_L2CAP_MODE_MASK) == BLE_BR_L2CAP_MODE_BASIC) {
        return 0;
    }

#if MYNEWT_VAL(BLE_BREDR_L2CAP_ERTM)
    chan->ertm = ble_br_l2cap_ertm_alloc();
    if (chan->ertm != NULL) {
        chan->mode = BLE_BR_L2CAP_MODE_ERTM;
        if ((mode & BLE_BR_L2CAP_MODE_MASK) == BLE_BR_L2CAP_MODE_ERTM_MANDATORY) {
            chan->flags |= BLE_BR_L2CAP_CHAN_F_MANDATORY;
        }
        if (mode & BLE_BR_L2CAP_MODE_F_NO_FCS) {
            chan->flags |= BLE_BR_L2CAP_CHAN_F_LOCAL_NO_FCS;
        }
        return 0;
    }
#endif

    if ((mode & BLE_BR_L2CAP_MODE_MASK) == BLE_BR_L2CAP_MODE_ERTM_MANDATORY) {
        return BLE_HS_ENOMEM;
    }

    return 0;
}

/*
 * Gives a channel ID no channel has. They are not given again at once, for
 * the peer may still send to a channel that is gone.
 */
static uint16_t
ble_br_l2cap_cid_alloc(void)
{
    uint16_t cid;
    int i;

    do {
        cid = ble_br_l2cap_next_cid;
        if (ble_br_l2cap_next_cid++ == BLE_BR_L2CAP_CID_DYN_MAX) {
            ble_br_l2cap_next_cid = BLE_BR_L2CAP_CID_DYN_MIN;
        }

        for (i = 0; i < MYNEWT_VAL(BLE_BREDR_L2CAP_MAX_CHANS); i++) {
            if (ble_br_l2cap_chans[i].conn != NULL &&
                ble_br_l2cap_chans[i].scid == cid) {
                break;
            }
        }
    } while (i < MYNEWT_VAL(BLE_BREDR_L2CAP_MAX_CHANS));

    return cid;
}

static struct ble_br_l2cap_chan *
ble_br_l2cap_chan_alloc(struct ble_br_conn *conn, uint16_t psm, uint8_t mode)
{
    struct ble_br_l2cap_chan *chan;
    int i;

    for (i = 0; i < MYNEWT_VAL(BLE_BREDR_L2CAP_MAX_CHANS); i++) {
        chan = &ble_br_l2cap_chans[i];
        if (chan->conn == NULL) {
            memset(chan, 0, sizeof(*chan));
            if (ble_br_l2cap_chan_set_mode(chan, mode) != 0) {
                return NULL;
            }

            chan->scid = ble_br_l2cap_cid_alloc();
            chan->conn = conn;
            chan->psm = psm;
            chan->peer_mtu = BLE_BR_L2CAP_MTU_DEFAULT;
            chan->mtu = MYNEWT_VAL(BLE_BREDR_L2CAP_MTU);
            chan->exp = ble_br_hs_deadline(BLE_BR_L2CAP_RTX_TIMEOUT);
            return chan;
        }
    }

    return NULL;
}

static struct ble_br_l2cap_chan *
ble_br_l2cap_chan_find(struct ble_br_conn *conn, uint16_t scid)
{
    struct ble_br_l2cap_chan *chan;
    int i;

    for (i = 0; i < MYNEWT_VAL(BLE_BREDR_L2CAP_MAX_CHANS); i++) {
        chan = &ble_br_l2cap_chans[i];
        if (chan->conn == conn && chan->scid == scid) {
            return chan;
        }
    }

    return NULL;
}

/* Finds the channel the peer has the given channel ID for */
static struct ble_br_l2cap_chan *
ble_br_l2cap_chan_find_peer(struct ble_br_conn *conn, uint16_t dcid)
{
    struct ble_br_l2cap_chan *chan;
    int i;

    for (i = 0; i < MYNEWT_VAL(BLE_BREDR_L2CAP_MAX_CHANS); i++) {
        chan = &ble_br_l2cap_chans[i];
        if (chan->conn == conn && chan->dcid == dcid &&
            chan->state != BLE_BR_L2CAP_CHAN_CONNECTING) {
            return chan;
        }
    }

    return NULL;
}

/* Frees the channel and tells its owner, whichever state it was in */
static void
ble_br_l2cap_chan_close(struct ble_br_l2cap_chan *chan, int status)
{
    const struct ble_br_l2cap_chan_ops *ops = chan->ops;
    void *arg = chan->arg;
    uint8_t state = chan->state;

    ble_br_l2cap_chan_free(chan);

    if (ops == NULL) {
        return;
    }

    if (state == BLE_BR_L2CAP_CHAN_OPEN) {
        ops->disconnected(chan, arg);
    } else {
        ops->connected(chan, status, arg);
    }
}

void
ble_br_l2cap_chan_drop(struct ble_br_l2cap_chan *chan, int status)
{
    ble_br_l2cap_disconnect(chan);
    ble_br_l2cap_chan_close(chan, status);
}

/* Puts an option with no value yet and gives where the value goes */
static uint8_t *
ble_br_l2cap_opt_put(uint8_t *p, uint8_t type, uint8_t len)
{
    p[0] = type;
    p[1] = len;
    memset(&p[2], 0, len);

    return &p[2];
}

/* Finds an option of the given length among the options of a command */
static const uint8_t *
ble_br_l2cap_opt_find(const uint8_t *opts, uint16_t len, uint8_t type, uint8_t opt_len)
{
    uint16_t off;

    for (off = 0; off + 2 <= len && off + 2 + opts[off + 1] <= len;
         off += 2 + opts[off + 1]) {
        if ((opts[off] & ~BLE_BR_L2CAP_OPT_HINT) == type && opts[off + 1] == opt_len) {
            return &opts[off + 2];
        }
    }

    return NULL;
}

#if MYNEWT_VAL(BLE_BREDR_L2CAP_ERTM)
/* Puts the option of enhanced retransmission mode and gives what follows it */
static uint8_t *
ble_br_l2cap_opt_put_ertm(uint8_t *p, uint8_t tx_window, uint8_t max_transmit,
                          uint16_t retrans_timeout, uint16_t monitor_timeout,
                          uint16_t mps)
{
    uint8_t *val;

    val = ble_br_l2cap_opt_put(p, BLE_BR_L2CAP_OPT_RFC, BLE_BR_L2CAP_OPT_RFC_LEN);
    val[0] = BLE_BR_L2CAP_RFC_MODE_ERTM;
    val[1] = tx_window;
    val[2] = max_transmit;
    put_le16(&val[3], retrans_timeout);
    put_le16(&val[5], monitor_timeout);
    put_le16(&val[7], mps);

    return p + BLE_BR_L2CAP_OPT_SZ(BLE_BR_L2CAP_OPT_RFC_LEN);
}

/* What the host takes; the peer has its own timeouts, none are asked for */
static uint8_t *
ble_br_l2cap_opt_put_ertm_local(uint8_t *p)
{
    return ble_br_l2cap_opt_put_ertm(p, MYNEWT_VAL(BLE_BREDR_L2CAP_ERTM_RX_WINDOW),
                                     MYNEWT_VAL(BLE_BREDR_L2CAP_ERTM_MAX_TRANSMIT),
                                     0, 0, BLE_BR_L2CAP_ERTM_MPS);
}

/* Goes for basic mode on a channel that was to be in another one */
static void
ble_br_l2cap_chan_set_basic(struct ble_br_l2cap_chan *chan)
{
    ble_br_l2cap_ertm_free(chan->ertm);
    chan->ertm = NULL;
    chan->mode = BLE_BR_L2CAP_MODE_BASIC;
}
#endif

/* Asks for what the host takes; the channel is gone if this gives an error */
static int
ble_br_l2cap_config_tx(struct ble_br_l2cap_chan *chan)
{
    uint8_t cmd[sizeof(struct ble_br_l2cap_config_req) + BLE_BR_L2CAP_OPT_SZ(BLE_BR_L2CAP_OPT_MTU_LEN) +
                BLE_BR_L2CAP_OPT_SZ(BLE_BR_L2CAP_OPT_RFC_LEN) +
                BLE_BR_L2CAP_OPT_SZ(BLE_BR_L2CAP_OPT_FCS_LEN)];
    uint8_t *val;
    uint8_t *p;

    chan->state = BLE_BR_L2CAP_CHAN_CONFIG;

#if MYNEWT_VAL(BLE_BREDR_L2CAP_ERTM)
    /* A mode is only proposed to a peer that does it */
    if (chan->mode == BLE_BR_L2CAP_MODE_ERTM &&
        !(chan->conn->l2cap_feat & BLE_BR_L2CAP_FEAT_ERTM)) {
        if (chan->flags & BLE_BR_L2CAP_CHAN_F_MANDATORY) {
            ble_br_l2cap_chan_drop(chan, BLE_HS_ENOTSUP);
            return BLE_HS_ENOTSUP;
        }
        ble_br_l2cap_chan_set_basic(chan);
    }
#endif

    p = cmd;
    put_le16(p, chan->dcid);
    put_le16(p + 2, 0);
    p += sizeof(struct ble_br_l2cap_config_req);

    val = ble_br_l2cap_opt_put(p, BLE_BR_L2CAP_OPT_MTU, BLE_BR_L2CAP_OPT_MTU_LEN);
    put_le16(val, chan->mtu);
    p += BLE_BR_L2CAP_OPT_SZ(BLE_BR_L2CAP_OPT_MTU_LEN);

#if MYNEWT_VAL(BLE_BREDR_L2CAP_ERTM)
    if (chan->mode == BLE_BR_L2CAP_MODE_ERTM) {
        p = ble_br_l2cap_opt_put_ertm_local(p);

        if (!(chan->conn->l2cap_feat & BLE_BR_L2CAP_FEAT_FCS)) {
            chan->flags &= ~BLE_BR_L2CAP_CHAN_F_LOCAL_NO_FCS;
        }
        if (chan->flags & BLE_BR_L2CAP_CHAN_F_LOCAL_NO_FCS) {
            val = ble_br_l2cap_opt_put(p, BLE_BR_L2CAP_OPT_FCS,
                                       BLE_BR_L2CAP_OPT_FCS_LEN);
            val[0] = BLE_BR_L2CAP_FCS_NONE;
            p += BLE_BR_L2CAP_OPT_SZ(BLE_BR_L2CAP_OPT_FCS_LEN);
        }
    } else if (chan->flags & BLE_BR_L2CAP_CHAN_F_RFC_BASIC) {
        ble_br_l2cap_opt_put(p, BLE_BR_L2CAP_OPT_RFC, BLE_BR_L2CAP_OPT_RFC_LEN);
        p += BLE_BR_L2CAP_OPT_SZ(BLE_BR_L2CAP_OPT_RFC_LEN);
    }
#endif

    chan->exp = ble_br_hs_deadline(BLE_BR_L2CAP_RTX_TIMEOUT);
    chan->ident = ble_br_l2cap_next_ident(chan->conn);

    return ble_br_l2cap_sig_tx(chan->conn, BLE_BR_L2CAP_SIG_CONFIG_REQ,
                               chan->ident, cmd, p - cmd);
}

#if MYNEWT_VAL(BLE_BREDR_L2CAP_ERTM)
/* The features of the peer are known: the channels that waited go on */
static void
ble_br_l2cap_info_done(struct ble_br_conn *conn, uint32_t feat)
{
    struct ble_br_l2cap_chan *chan;
    int i;

    conn->l2cap_feat = feat;
    conn->l2cap_info_state = BLE_BR_L2CAP_INFO_DONE;

    for (i = 0; i < MYNEWT_VAL(BLE_BREDR_L2CAP_MAX_CHANS); i++) {
        chan = &ble_br_l2cap_chans[i];
        if (chan->conn == conn && (chan->flags & BLE_BR_L2CAP_CHAN_F_WAIT_INFO)) {
            chan->flags &= ~BLE_BR_L2CAP_CHAN_F_WAIT_INFO;
            ble_br_l2cap_config_tx(chan);
        }
    }
}

static void
ble_br_l2cap_rx_info_rsp(struct ble_br_conn *conn, uint8_t ident,
                         const uint8_t *data, uint16_t len)
{
    uint32_t feat;

    if (conn->l2cap_info_state != BLE_BR_L2CAP_INFO_PENDING ||
        conn->l2cap_info_ident != ident) {
        return;
    }

    /* A peer that does not tell its features has none */
    feat = 0;
    if (len >= 8 && get_le16(data) == BLE_BR_L2CAP_INFO_EXT_FEATURES &&
        get_le16(data + 2) == BLE_BR_L2CAP_INFO_SUCCESS) {
        feat = get_le32(data + 4);
    }

    ble_br_l2cap_info_done(conn, feat);
}
#endif

/* Starts the configuration of a channel the peer agreed to */
static void
ble_br_l2cap_config_start(struct ble_br_l2cap_chan *chan)
{
#if MYNEWT_VAL(BLE_BREDR_L2CAP_ERTM)
    struct ble_br_conn *conn = chan->conn;
    uint16_t type;

    /* The modes the peer does have to be known to propose one */
    if (chan->mode == BLE_BR_L2CAP_MODE_ERTM &&
        conn->l2cap_info_state != BLE_BR_L2CAP_INFO_DONE) {
        chan->state = BLE_BR_L2CAP_CHAN_CONFIG;
        chan->flags |= BLE_BR_L2CAP_CHAN_F_WAIT_INFO;
        chan->exp = ble_br_hs_deadline(BLE_BR_L2CAP_RTX_TIMEOUT);

        if (conn->l2cap_info_state == BLE_BR_L2CAP_INFO_NONE) {
            conn->l2cap_info_state = BLE_BR_L2CAP_INFO_PENDING;
            conn->l2cap_info_ident = ble_br_l2cap_next_ident(conn);
            type = htole16(BLE_BR_L2CAP_INFO_EXT_FEATURES);
            ble_br_l2cap_sig_tx(conn, BLE_BR_L2CAP_SIG_INFO_REQ,
                                conn->l2cap_info_ident, &type, sizeof(type));
        }
        return;
    }
#endif

    ble_br_l2cap_config_tx(chan);
}

static void
ble_br_l2cap_chan_check_open(struct ble_br_l2cap_chan *chan)
{
    const uint8_t done = BLE_BR_L2CAP_CHAN_F_LOCAL_CFG | BLE_BR_L2CAP_CHAN_F_PEER_CFG;

    if (chan->state == BLE_BR_L2CAP_CHAN_CONFIG && (chan->flags & done) == done) {
#if MYNEWT_VAL(BLE_BREDR_L2CAP_ERTM)
        /* Frames go with no FCS only if both sides proposed it */
        if (chan->mode == BLE_BR_L2CAP_MODE_ERTM) {
            chan->ertm->fcs = !(chan->flags & BLE_BR_L2CAP_CHAN_F_LOCAL_NO_FCS) ||
                              !(chan->flags & BLE_BR_L2CAP_CHAN_F_PEER_NO_FCS);
        }
#endif
        chan->state = BLE_BR_L2CAP_CHAN_OPEN;
        chan->ops->connected(chan, 0, chan->arg);
    }
}

static void
ble_br_l2cap_conn_rsp_tx(struct ble_br_conn *conn, uint8_t ident, uint16_t dcid,
                         uint16_t scid, uint16_t result, uint16_t status)
{
    struct ble_br_l2cap_conn_rsp rsp;

    rsp.dcid = htole16(dcid);
    rsp.scid = htole16(scid);
    rsp.result = htole16(result);
    rsp.status = htole16(status);

    ble_br_l2cap_sig_tx(conn, BLE_BR_L2CAP_SIG_CONN_RSP, ident, &rsp, sizeof(rsp));
}

static int
ble_br_l2cap_rx_conn_req(struct ble_br_conn *conn, uint8_t ident,
                         const uint8_t *data, uint16_t len)
{
    const struct ble_br_l2cap_conn_req *req = (const void *)data;
    struct ble_br_l2cap_server *server;
    struct ble_br_l2cap_chan *chan;
    uint16_t result;
    uint16_t scid;
    uint16_t psm;

    if (len != sizeof(*req)) {
        return BLE_HS_EBADDATA;
    }

    psm = le16toh(req->psm);
    scid = le16toh(req->scid);
    chan = NULL;

    /* A request sent again, or made up, takes no channel */
    if (scid < BLE_BR_L2CAP_CID_DYN_MIN) {
        ble_br_l2cap_conn_rsp_tx(conn, ident, 0, scid,
                                 BLE_BR_L2CAP_CONN_INVALID_SCID, 0);
        return 0;
    }
    if (ble_br_l2cap_chan_find_peer(conn, scid) != NULL) {
        ble_br_l2cap_conn_rsp_tx(conn, ident, 0, scid,
                                 BLE_BR_L2CAP_CONN_SCID_IN_USE, 0);
        return 0;
    }

    SLIST_FOREACH(server, &ble_br_l2cap_servers, next) {
        if (server->psm == psm) {
            break;
        }
    }

    if (server == NULL) {
        result = BLE_BR_L2CAP_CONN_PSM_NOT_SUPP;
    } else {
        result = BLE_BR_L2CAP_CONN_NO_RESOURCES;
        chan = ble_br_l2cap_chan_alloc(conn, psm, server->mode);
        if (chan != NULL) {
            if (server->accept(conn->handle, &chan->ops, &chan->arg) == 0) {
                result = BLE_BR_L2CAP_CONN_SUCCESS;
            } else {
                ble_br_l2cap_chan_free(chan);
                chan = NULL;
            }
        }
    }

    if (chan == NULL) {
        ble_br_l2cap_conn_rsp_tx(conn, ident, 0, scid, result, 0);
        return 0;
    }

    chan->dcid = scid;
    chan->encrypt = (server->flags & BLE_BR_L2CAP_SERVER_F_ENCRYPT) != 0;

    /* The answer waits for the link to be encrypted, which the host asks
     * for: the peer may not do so. If it can not be asked for, the peer may
     * be at it already, with the request ahead of the event that tells.
     */
    if (chan->encrypt && !conn->sec_state.encrypted) {
        ble_br_gap_security_initiate_conn(conn);

        chan->state = BLE_BR_L2CAP_CHAN_WAIT_ENC;
        chan->exp = ble_br_hs_deadline(BLE_BR_L2CAP_ERTX_TIMEOUT);
        chan->ident = ident;
        ble_br_l2cap_conn_rsp_tx(conn, ident, chan->scid, scid,
                                 BLE_BR_L2CAP_CONN_PENDING,
                                 BLE_BR_L2CAP_CONN_STATUS_AUTHEN);
        return 0;
    }

    ble_br_l2cap_conn_rsp_tx(conn, ident, chan->scid, scid, result, 0);
    ble_br_l2cap_config_start(chan);

    return 0;
}

void
ble_br_l2cap_enc_change(struct ble_br_conn *conn)
{
    struct ble_br_l2cap_chan *chan;
    int i;

    for (i = 0; i < MYNEWT_VAL(BLE_BREDR_L2CAP_MAX_CHANS); i++) {
        chan = &ble_br_l2cap_chans[i];
        if (chan->conn != conn) {
            continue;
        }

        if (chan->state != BLE_BR_L2CAP_CHAN_WAIT_ENC) {
            /* A channel that takes an encrypted link does not go on with
             * one that is no more
             */
            if (chan->encrypt && !conn->sec_state.encrypted) {
                ble_br_l2cap_chan_drop(chan, BLE_HS_EAUTHEN);
            }
            continue;
        }

        if (conn->sec_state.encrypted) {
            ble_br_l2cap_conn_rsp_tx(conn, chan->ident, chan->scid, chan->dcid,
                                     BLE_BR_L2CAP_CONN_SUCCESS, 0);
            ble_br_l2cap_config_start(chan);
        } else {
            ble_br_l2cap_conn_rsp_tx(conn, chan->ident, 0, chan->dcid,
                                     BLE_BR_L2CAP_CONN_SECURITY_BLOCK, 0);
            ble_br_l2cap_chan_close(chan, BLE_HS_EAUTHEN);
        }
    }
}

static void
ble_br_l2cap_rx_conn_rsp(struct ble_br_conn *conn, uint8_t ident,
                         const uint8_t *data, uint16_t len)
{
    const struct ble_br_l2cap_conn_rsp *rsp = (const void *)data;
    struct ble_br_l2cap_disconn req;
    struct ble_br_l2cap_chan *chan;

    if (len != sizeof(*rsp)) {
        return;
    }

    chan = ble_br_l2cap_chan_find(conn, le16toh(rsp->scid));
    if (chan == NULL) {
        /* The owner gave the channel up: the peer is not to keep its end */
        if (le16toh(rsp->result) == BLE_BR_L2CAP_CONN_SUCCESS &&
            le16toh(rsp->dcid) >= BLE_BR_L2CAP_CID_DYN_MIN &&
            le16toh(rsp->scid) >= BLE_BR_L2CAP_CID_DYN_MIN) {
            req.dcid = rsp->dcid;
            req.scid = rsp->scid;
            ble_br_l2cap_sig_tx(conn, BLE_BR_L2CAP_SIG_DISCONN_REQ,
                                ble_br_l2cap_next_ident(conn), &req, sizeof(req));
        }
        return;
    }
    if (chan->state != BLE_BR_L2CAP_CHAN_CONNECTING || chan->ident != ident) {
        return;
    }

    switch (le16toh(rsp->result)) {
    case BLE_BR_L2CAP_CONN_SUCCESS:
        chan->dcid = le16toh(rsp->dcid);
        ble_br_l2cap_config_start(chan);
        break;

    case BLE_BR_L2CAP_CONN_PENDING:
        chan->exp = ble_br_hs_deadline(BLE_BR_L2CAP_ERTX_TIMEOUT);
        break;

    case BLE_BR_L2CAP_CONN_SECURITY_BLOCK:
        ble_br_l2cap_chan_close(chan, BLE_HS_EAUTHEN);
        break;

    default:
        ble_br_l2cap_chan_close(chan, BLE_HS_EREJECT);
        break;
    }
}

/* Result of a request, for the host only: the channel cannot go on */
#define BLE_BR_L2CAP_CONFIG_DROP 0xffff

/*
 * Takes the mode the peer asks for, with what goes with it; rfc is NULL for
 * basic mode. Gives the result for the response and the option to put in it.
 */
static uint16_t
ble_br_l2cap_config_peer_mode(struct ble_br_l2cap_chan *chan, const uint8_t *rfc,
                              uint8_t *opts, uint8_t *opts_len)
{
    uint8_t mode;

    mode = rfc != NULL ? rfc[0] : BLE_BR_L2CAP_RFC_MODE_BASIC;

#if MYNEWT_VAL(BLE_BREDR_L2CAP_ERTM)
    if (chan->mode == BLE_BR_L2CAP_MODE_ERTM) {
        if (mode == BLE_BR_L2CAP_RFC_MODE_ERTM) {
            /* A window and a payload size are needed to send anything */
            if (rfc[1] == 0 || get_le16(&rfc[7]) == 0) {
                return BLE_BR_L2CAP_CONFIG_REJECTED;
            }

            /* What is on its way goes as it was agreed */
            if (chan->state == BLE_BR_L2CAP_CHAN_OPEN &&
                !STAILQ_EMPTY(&chan->ertm->txq)) {
                return BLE_BR_L2CAP_CONFIG_REJECTED;
            }

            chan->ertm->tx_window =
                BLE_BR_MIN(rfc[1], MYNEWT_VAL(BLE_BREDR_L2CAP_ERTM_TX_WINDOW));
            chan->ertm->max_transmit = rfc[2];
            chan->ertm->tx_mps = BLE_BR_MIN(get_le16(&rfc[7]), BLE_BR_L2CAP_ERTM_MPS);

            /* How the host sends, with its timeouts */
            ble_br_l2cap_opt_put_ertm(opts, chan->ertm->tx_window, rfc[2],
                                      BLE_BR_L2CAP_ERTM_RETRANS_TIMEOUT,
                                      BLE_BR_L2CAP_ERTM_MONITOR_TIMEOUT,
                                      chan->ertm->tx_mps);
            *opts_len = BLE_BR_L2CAP_OPT_SZ(BLE_BR_L2CAP_OPT_RFC_LEN);
            return BLE_BR_L2CAP_CONFIG_SUCCESS;
        }

        if (chan->state != BLE_BR_L2CAP_CHAN_OPEN) {
            if (chan->flags & BLE_BR_L2CAP_CHAN_F_MANDATORY) {
                return BLE_BR_L2CAP_CONFIG_DROP;
            }

            /* Basic mode goes first, for the peer may do nothing else */
            if (mode == BLE_BR_L2CAP_RFC_MODE_BASIC) {
                ble_br_l2cap_chan_set_basic(chan);
                return BLE_BR_L2CAP_CONFIG_SUCCESS;
            }
        }

        ble_br_l2cap_opt_put_ertm_local(opts);
        *opts_len = BLE_BR_L2CAP_OPT_SZ(BLE_BR_L2CAP_OPT_RFC_LEN);
        return BLE_BR_L2CAP_CONFIG_UNACCEPTABLE;
    }
#endif

    if (mode != BLE_BR_L2CAP_RFC_MODE_BASIC) {
        ble_br_l2cap_opt_put(opts, BLE_BR_L2CAP_OPT_RFC, BLE_BR_L2CAP_OPT_RFC_LEN);
        *opts_len = BLE_BR_L2CAP_OPT_SZ(BLE_BR_L2CAP_OPT_RFC_LEN);
        return BLE_BR_L2CAP_CONFIG_UNACCEPTABLE;
    }

    return BLE_BR_L2CAP_CONFIG_SUCCESS;
}

static int
ble_br_l2cap_rx_config_req(struct ble_br_conn *conn, uint8_t ident,
                           const uint8_t *data, uint16_t len)
{
    const struct ble_br_l2cap_config_req *req = (const void *)data;
    struct {
        struct ble_br_l2cap_config_rsp rsp;
        uint8_t opts[BLE_BR_L2CAP_OPT_SZ(BLE_BR_L2CAP_OPT_RFC_LEN)];
    } __attribute__((packed)) cmd;
    struct ble_br_l2cap_chan *chan;
    uint16_t peer_mtu;
    uint16_t result;
    uint16_t flags;
    uint8_t opts_len;
    uint8_t opt_type;
    uint8_t opt_len;
    uint16_t off;
#if MYNEWT_VAL(BLE_BREDR_L2CAP_ERTM)
    uint8_t mode;
#endif

    if (len < sizeof(*req)) {
        return BLE_HS_EBADDATA;
    }

    chan = ble_br_l2cap_chan_find(conn, le16toh(req->dcid));
    if (chan == NULL) {
        ble_br_l2cap_reject_tx(conn, ident, BLE_BR_L2CAP_REJECT_INVALID_CID,
                               le16toh(req->dcid), 0);
        return 0;
    }
    if (chan->state == BLE_BR_L2CAP_CHAN_CONNECTING ||
        chan->state == BLE_BR_L2CAP_CHAN_WAIT_ENC) {
        return 0;
    }

    flags = le16toh(req->flags);
    result = BLE_BR_L2CAP_CONFIG_SUCCESS;
    peer_mtu = chan->peer_mtu;
    opts_len = 0;
#if MYNEWT_VAL(BLE_BREDR_L2CAP_ERTM)
    mode = chan->mode;
#endif

    for (off = sizeof(*req); off < len; off += 2 + opt_len) {
        if (off + 2 > len || off + 2 + data[off + 1] > len) {
            result = BLE_BR_L2CAP_CONFIG_REJECTED;
            break;
        }

        opt_type = data[off];
        opt_len = data[off + 1];

        switch (opt_type & ~BLE_BR_L2CAP_OPT_HINT) {
        case BLE_BR_L2CAP_OPT_MTU:
            if (opt_len != BLE_BR_L2CAP_OPT_MTU_LEN) {
                result = BLE_BR_L2CAP_CONFIG_REJECTED;
            } else if (get_le16(&data[off + 2]) < BLE_BR_L2CAP_MTU_MIN) {
                result = BLE_BR_L2CAP_CONFIG_UNACCEPTABLE;
                put_le16(ble_br_l2cap_opt_put(cmd.opts, BLE_BR_L2CAP_OPT_MTU,
                                              BLE_BR_L2CAP_OPT_MTU_LEN),
                         BLE_BR_L2CAP_MTU_MIN);
                opts_len = BLE_BR_L2CAP_OPT_SZ(BLE_BR_L2CAP_OPT_MTU_LEN);
            } else {
                peer_mtu = get_le16(&data[off + 2]);
            }
            break;

        case BLE_BR_L2CAP_OPT_RFC:
            if (opt_len != BLE_BR_L2CAP_OPT_RFC_LEN) {
                result = BLE_BR_L2CAP_CONFIG_REJECTED;
            } else {
                chan->flags |= BLE_BR_L2CAP_CHAN_F_PEER_RFC;
                result = ble_br_l2cap_config_peer_mode(chan, &data[off + 2],
                                                       cmd.opts, &opts_len);
            }
            break;

        case BLE_BR_L2CAP_OPT_FCS:
#if MYNEWT_VAL(BLE_BREDR_L2CAP_ERTM)
            if (opt_len == BLE_BR_L2CAP_OPT_FCS_LEN &&
                chan->state != BLE_BR_L2CAP_CHAN_OPEN) {
                if (data[off + 2] == BLE_BR_L2CAP_FCS_NONE) {
                    chan->flags |= BLE_BR_L2CAP_CHAN_F_PEER_NO_FCS;
                } else {
                    chan->flags &= ~BLE_BR_L2CAP_CHAN_F_PEER_NO_FCS;
                }
            }
#endif
            break;

        case BLE_BR_L2CAP_OPT_FLUSH_TIMEOUT:
        case BLE_BR_L2CAP_OPT_QOS:
            break;

        default:
            if (!(opt_type & BLE_BR_L2CAP_OPT_HINT)) {
                result = BLE_BR_L2CAP_CONFIG_UNKNOWN_OPTS;
                cmd.opts[0] = opt_type;
                cmd.opts[1] = 0;
                opts_len = 2;
            }
            break;
        }

        if (result != BLE_BR_L2CAP_CONFIG_SUCCESS) {
            break;
        }
    }

    /* A request that names no mode asks for the basic one, or for the one
     * in use on a channel that is open
     */
    if (result == BLE_BR_L2CAP_CONFIG_SUCCESS &&
        chan->state != BLE_BR_L2CAP_CHAN_OPEN &&
        !(flags & BLE_BR_L2CAP_CONFIG_F_CONTINUATION) &&
        !(chan->flags & BLE_BR_L2CAP_CHAN_F_PEER_RFC)) {
        result = ble_br_l2cap_config_peer_mode(chan, NULL, cmd.opts, &opts_len);
    }
    if (!(flags & BLE_BR_L2CAP_CONFIG_F_CONTINUATION)) {
        chan->flags &= ~BLE_BR_L2CAP_CHAN_F_PEER_RFC;
    }

    if (result == BLE_BR_L2CAP_CONFIG_DROP) {
        ble_br_l2cap_chan_drop(chan, BLE_HS_ENOTSUP);
        return 0;
    }

    /* A request the host refuses changes nothing */
    if (result == BLE_BR_L2CAP_CONFIG_SUCCESS) {
        chan->peer_mtu = peer_mtu;
    }

    cmd.rsp.scid = htole16(chan->dcid);
    cmd.rsp.flags = htole16(flags & BLE_BR_L2CAP_CONFIG_F_CONTINUATION);
    cmd.rsp.result = htole16(result);

    ble_br_l2cap_sig_tx(conn, BLE_BR_L2CAP_SIG_CONFIG_RSP, ident, &cmd,
                        sizeof(cmd.rsp) + opts_len);

#if MYNEWT_VAL(BLE_BREDR_L2CAP_ERTM)
    /* The request of the host has to name the mode the peer insisted on */
    if (mode != chan->mode) {
        chan->flags &=
            ~(BLE_BR_L2CAP_CHAN_F_LOCAL_CFG | BLE_BR_L2CAP_CHAN_F_WAIT_INFO);
        chan->flags |= BLE_BR_L2CAP_CHAN_F_RFC_BASIC;
        ble_br_l2cap_config_tx(chan);
    }
#endif

    if (result == BLE_BR_L2CAP_CONFIG_SUCCESS &&
        !(flags & BLE_BR_L2CAP_CONFIG_F_CONTINUATION)) {
        chan->flags |= BLE_BR_L2CAP_CHAN_F_PEER_CFG;
        ble_br_l2cap_chan_check_open(chan);
    }

    return 0;
}

/*
 * Changes what the host asks for after the peer refused it, if there is
 * something else to ask for; opts are the options of the response.
 */
static int
ble_br_l2cap_config_retry(struct ble_br_l2cap_chan *chan, uint16_t result,
                          const uint8_t *opts, uint16_t len)
{
    const uint8_t *val;
    uint16_t mtu;

    if (chan->cfg_retries >= BLE_BR_L2CAP_CONFIG_RETRIES) {
        return BLE_HS_EREJECT;
    }
    chan->cfg_retries++;

    if (result == BLE_BR_L2CAP_CONFIG_UNKNOWN_OPTS) {
        /* The FCS option is the only one the host can do without */
        if (!(chan->flags & BLE_BR_L2CAP_CHAN_F_LOCAL_NO_FCS)) {
            return BLE_HS_EREJECT;
        }
        chan->flags &= ~BLE_BR_L2CAP_CHAN_F_LOCAL_NO_FCS;
        return 0;
    }

    /* The MTU the peer proposes will do if the host has room for it */
    val = ble_br_l2cap_opt_find(opts, len, BLE_BR_L2CAP_OPT_MTU,
                                BLE_BR_L2CAP_OPT_MTU_LEN);
    if (val == NULL) {
        return BLE_HS_EREJECT;
    }

    mtu = get_le16(val);
    if (mtu < BLE_BR_L2CAP_MTU_MIN || mtu > MYNEWT_VAL(BLE_BREDR_L2CAP_MTU) ||
        mtu == chan->mtu) {
        return BLE_HS_EREJECT;
    }
    chan->mtu = mtu;

    return 0;
}

static void
ble_br_l2cap_rx_config_rsp(struct ble_br_conn *conn, uint8_t ident,
                           const uint8_t *data, uint16_t len)
{
    const struct ble_br_l2cap_config_rsp *rsp = (const void *)data;
    struct ble_br_l2cap_chan *chan;
    uint16_t result;
#if MYNEWT_VAL(BLE_BREDR_L2CAP_ERTM)
    const uint8_t *rfc;
#endif

    if (len < sizeof(*rsp)) {
        return;
    }

    chan = ble_br_l2cap_chan_find(conn, le16toh(rsp->scid));
    if (chan == NULL || chan->state != BLE_BR_L2CAP_CHAN_CONFIG ||
        chan->ident != ident) {
        return;
    }

    result = le16toh(rsp->result);

#if MYNEWT_VAL(BLE_BREDR_L2CAP_ERTM)
    /* Nothing was asked yet */
    if (chan->flags & BLE_BR_L2CAP_CHAN_F_WAIT_INFO) {
        return;
    }

    if (chan->mode == BLE_BR_L2CAP_MODE_ERTM) {
        rfc = ble_br_l2cap_opt_find(data + sizeof(*rsp), len - sizeof(*rsp),
                                    BLE_BR_L2CAP_OPT_RFC, BLE_BR_L2CAP_OPT_RFC_LEN);

        if (result == BLE_BR_L2CAP_CONFIG_UNACCEPTABLE && rfc != NULL &&
            rfc[0] == BLE_BR_L2CAP_RFC_MODE_BASIC) {
            if (chan->flags & BLE_BR_L2CAP_CHAN_F_MANDATORY) {
                ble_br_l2cap_chan_drop(chan, BLE_HS_ENOTSUP);
                return;
            }

            /* The peer only takes basic mode, which goes first */
            ble_br_l2cap_chan_set_basic(chan);
            chan->flags |= BLE_BR_L2CAP_CHAN_F_RFC_BASIC;
            ble_br_l2cap_config_tx(chan);
            return;
        }

        /* A peer that agrees does so to the mode it was asked for */
        if (result == BLE_BR_L2CAP_CONFIG_SUCCESS && rfc != NULL &&
            rfc[0] != BLE_BR_L2CAP_RFC_MODE_ERTM) {
            result = BLE_BR_L2CAP_CONFIG_REJECTED;
        }
    }
#endif

    switch (result) {
    case BLE_BR_L2CAP_CONFIG_SUCCESS:
        break;

    case BLE_BR_L2CAP_CONFIG_PENDING:
        chan->exp = ble_br_hs_deadline(BLE_BR_L2CAP_ERTX_TIMEOUT);
        return;

    case BLE_BR_L2CAP_CONFIG_UNACCEPTABLE:
    case BLE_BR_L2CAP_CONFIG_UNKNOWN_OPTS:
        if (ble_br_l2cap_config_retry(chan, result, data + sizeof(*rsp),
                                      len - sizeof(*rsp)) == 0) {
            ble_br_l2cap_config_tx(chan);
            return;
        }
        /* Fall through */

    default:
        ble_br_l2cap_chan_drop(chan, BLE_HS_EREJECT);
        return;
    }

    if (!(le16toh(rsp->flags) & BLE_BR_L2CAP_CONFIG_F_CONTINUATION)) {
        chan->flags |= BLE_BR_L2CAP_CHAN_F_LOCAL_CFG;
        ble_br_l2cap_chan_check_open(chan);
    }
}

static int
ble_br_l2cap_rx_disconn_req(struct ble_br_conn *conn, uint8_t ident,
                            const uint8_t *data, uint16_t len)
{
    const struct ble_br_l2cap_disconn *req = (const void *)data;
    struct ble_br_l2cap_chan *chan;

    if (len != sizeof(*req)) {
        return BLE_HS_EBADDATA;
    }

    chan = ble_br_l2cap_chan_find(conn, le16toh(req->dcid));
    if (chan == NULL) {
        /* The channel is gone already, as when both ends close it at once:
         * the peer still waits for its answer
         */
        ble_br_l2cap_sig_tx(conn, BLE_BR_L2CAP_SIG_DISCONN_RSP, ident, req,
                            sizeof(*req));
        return 0;
    }

    /* A request that does not name both ends is not for the channel, and
     * the peer names none of a channel it did not agree to yet
     */
    if (chan->state == BLE_BR_L2CAP_CHAN_CONNECTING ||
        chan->dcid != le16toh(req->scid)) {
        return 0;
    }

    ble_br_l2cap_sig_tx(conn, BLE_BR_L2CAP_SIG_DISCONN_RSP, ident, req, sizeof(*req));
    ble_br_l2cap_chan_close(chan, BLE_HS_EDONE);

    return 0;
}

static int
ble_br_l2cap_rx_info_req(struct ble_br_conn *conn, uint8_t ident,
                         const uint8_t *data, uint16_t len)
{
    struct {
        uint16_t type;
        uint16_t result;
        uint8_t data[8];
    } __attribute__((packed)) rsp;
    uint16_t rsp_len;

    if (len != sizeof(rsp.type)) {
        return BLE_HS_EBADDATA;
    }

    memset(&rsp, 0, sizeof(rsp));
    memcpy(&rsp.type, data, sizeof(rsp.type));
    rsp.result = htole16(BLE_BR_L2CAP_INFO_SUCCESS);
    rsp_len = sizeof(rsp.type) + sizeof(rsp.result);

    switch (le16toh(rsp.type)) {
    case BLE_BR_L2CAP_INFO_EXT_FEATURES:
#if MYNEWT_VAL(BLE_BREDR_L2CAP_ERTM)
        put_le32(rsp.data, BLE_BR_L2CAP_FEAT_FIXED_CHANS |
                               BLE_BR_L2CAP_FEAT_ERTM | BLE_BR_L2CAP_FEAT_FCS);
#else
        put_le32(rsp.data, BLE_BR_L2CAP_FEAT_FIXED_CHANS);
#endif
        rsp_len += 4;
        break;

    case BLE_BR_L2CAP_INFO_FIXED_CHANS:
        rsp.data[0] = BLE_BR_L2CAP_FIXED_CHAN_SIG;
        rsp_len += 8;
        break;

    default:
        rsp.result = htole16(BLE_BR_L2CAP_INFO_NOT_SUPP);
        break;
    }

    ble_br_l2cap_sig_tx(conn, BLE_BR_L2CAP_SIG_INFO_RSP, ident, &rsp, rsp_len);

    return 0;
}

/*
 * Answers a signalling PDU larger than what the host takes, which starts at
 * the given offset: an echo gets back what the host takes of it, for its data
 * means nothing, and anything else is rejected.
 */
static void
ble_br_l2cap_rx_sig_oversize(struct ble_br_conn *conn, struct os_mbuf *om, uint16_t off)
{
    const struct ble_br_l2cap_sig_hdr *hdr;
    uint8_t buf[BLE_BR_L2CAP_SIG_MTU];
    uint16_t total;

    total = BLE_BR_MIN(OS_MBUF_PKTLEN(om) - off, sizeof(buf));
    if (total < sizeof(*hdr)) {
        return;
    }
    os_mbuf_copydata(om, off, total, buf);

    hdr = (const void *)buf;
    if (hdr->ident == 0) {
        return;
    }

    if (hdr->code == BLE_BR_L2CAP_SIG_ECHO_REQ) {
        ble_br_l2cap_sig_tx(conn, BLE_BR_L2CAP_SIG_ECHO_RSP, hdr->ident, hdr + 1,
                            BLE_BR_MIN(le16toh(hdr->len), total - sizeof(*hdr)));
    } else {
        ble_br_l2cap_reject_tx(conn, hdr->ident, BLE_BR_L2CAP_REJECT_MTU_EXCEEDED,
                               BLE_BR_L2CAP_SIG_MTU, 0);
    }
}

static void
ble_br_l2cap_rx_sig(struct ble_br_conn *conn, struct os_mbuf *om)
{
    const struct ble_br_l2cap_sig_hdr *hdr;
    uint8_t buf[BLE_BR_L2CAP_SIG_MTU];
    uint16_t total;
    uint16_t len;
    uint16_t off;
    int rc;

    total = OS_MBUF_PKTLEN(om);
    if (total > sizeof(buf)) {
        return;
    }
    os_mbuf_copydata(om, 0, total, buf);

    for (off = 0; off + sizeof(*hdr) <= total; off += sizeof(*hdr) + len) {
        hdr = (const void *)&buf[off];
        len = le16toh(hdr->len);
        if (hdr->ident == 0) {
            return;
        }
        if (off + sizeof(*hdr) + len > total) {
            ble_br_l2cap_reject_tx(conn, hdr->ident,
                                   BLE_BR_L2CAP_REJECT_NOT_UNDERSTOOD, 0, 0);
            return;
        }

        rc = 0;

        switch (hdr->code) {
        case BLE_BR_L2CAP_SIG_CONN_REQ:
            rc = ble_br_l2cap_rx_conn_req(conn, hdr->ident,
                                          (const void *)(hdr + 1), len);
            break;

        case BLE_BR_L2CAP_SIG_CONN_RSP:
            ble_br_l2cap_rx_conn_rsp(conn, hdr->ident, (const void *)(hdr + 1), len);
            break;

        case BLE_BR_L2CAP_SIG_CONFIG_REQ:
            rc = ble_br_l2cap_rx_config_req(conn, hdr->ident,
                                            (const void *)(hdr + 1), len);
            break;

        case BLE_BR_L2CAP_SIG_CONFIG_RSP:
            ble_br_l2cap_rx_config_rsp(conn, hdr->ident, (const void *)(hdr + 1), len);
            break;

        case BLE_BR_L2CAP_SIG_DISCONN_REQ:
            rc = ble_br_l2cap_rx_disconn_req(conn, hdr->ident,
                                             (const void *)(hdr + 1), len);
            break;

        case BLE_BR_L2CAP_SIG_ECHO_REQ:
            ble_br_l2cap_sig_tx(conn, BLE_BR_L2CAP_SIG_ECHO_RSP, hdr->ident,
                                hdr + 1, len);
            break;

        case BLE_BR_L2CAP_SIG_INFO_REQ:
            rc = ble_br_l2cap_rx_info_req(conn, hdr->ident,
                                          (const void *)(hdr + 1), len);
            break;

#if MYNEWT_VAL(BLE_BREDR_L2CAP_ERTM)
        case BLE_BR_L2CAP_SIG_INFO_RSP:
            ble_br_l2cap_rx_info_rsp(conn, hdr->ident, (const void *)(hdr + 1), len);
            break;

        case BLE_BR_L2CAP_SIG_CMD_REJECT:
            /* A peer that knows of no features has none */
            ble_br_l2cap_rx_info_rsp(conn, hdr->ident, NULL, 0);
            break;
#else
        case BLE_BR_L2CAP_SIG_CMD_REJECT:
        case BLE_BR_L2CAP_SIG_INFO_RSP:
#endif
        case BLE_BR_L2CAP_SIG_DISCONN_RSP:
        case BLE_BR_L2CAP_SIG_ECHO_RSP:
            break;

        default:
            rc = BLE_HS_ENOTSUP;
            break;
        }

        /* The peer waits for an answer to what the host makes nothing of */
        if (rc != 0) {
            ble_br_l2cap_reject_tx(conn, hdr->ident,
                                   BLE_BR_L2CAP_REJECT_NOT_UNDERSTOOD, 0, 0);
        }

        /* A handler may have ended the connection */
        if (!(conn->flags & BLE_BR_CONN_F_CONNECTED)) {
            return;
        }
    }
}

void
ble_br_l2cap_rx(struct ble_br_conn *conn, uint8_t pb, struct os_mbuf *om)
{
    struct ble_br_l2cap_chan *chan;
    struct ble_l2cap_hdr hdr;
    uint16_t cid;
    uint16_t len;

    if (pb == BLE_HCI_PB_MIDDLE) {
        if (conn->rx_om == NULL) {
            os_mbuf_free_chain(om);
            return;
        }
        os_mbuf_concat(conn->rx_om, om);
    } else {
        os_mbuf_free_chain(conn->rx_om);
        conn->rx_om = om;
        conn->rx_len = 0;
    }

    /* The header may come in more than a fragment, as anything else */
    if (conn->rx_len == 0) {
        if (os_mbuf_copydata(conn->rx_om, 0, sizeof(hdr), &hdr) != 0) {
            return;
        }

        len = le16toh(hdr.len);
        if (len > BLE_BR_L2CAP_RX_MAX && len > BLE_BR_L2CAP_SIG_MTU) {
            if (le16toh(hdr.cid) == BLE_BR_L2CAP_CID_SIG) {
                ble_br_l2cap_rx_sig_oversize(conn, conn->rx_om, sizeof(hdr));
            }
            goto drop;
        }
        conn->rx_len = sizeof(hdr) + len;
    }

    if (OS_MBUF_PKTLEN(conn->rx_om) < conn->rx_len) {
        return;
    }
    if (OS_MBUF_PKTLEN(conn->rx_om) > conn->rx_len) {
        goto drop;
    }

    om = conn->rx_om;
    conn->rx_om = NULL;

    os_mbuf_copydata(om, 0, sizeof(hdr), &hdr);
    os_mbuf_adj(om, sizeof(hdr));
    cid = le16toh(hdr.cid);

    if (cid == BLE_BR_L2CAP_CID_SIG) {
        if (OS_MBUF_PKTLEN(om) > BLE_BR_L2CAP_SIG_MTU) {
            ble_br_l2cap_rx_sig_oversize(conn, om, 0);
        } else {
            ble_br_l2cap_rx_sig(conn, om);
        }
    } else {
        chan = ble_br_l2cap_chan_find(conn, cid);
#if MYNEWT_VAL(BLE_BREDR_L2CAP_ERTM)
        if (chan != NULL && chan->state == BLE_BR_L2CAP_CHAN_OPEN &&
            chan->mode == BLE_BR_L2CAP_MODE_ERTM) {
            ble_br_l2cap_ertm_rx(chan, om);
            return;
        }

        /* Only the frames of the other mode are larger than the MTU */
        if (OS_MBUF_PKTLEN(om) > MYNEWT_VAL(BLE_BREDR_L2CAP_MTU)) {
            chan = NULL;
        }
#endif
        if (chan != NULL && chan->state == BLE_BR_L2CAP_CHAN_OPEN) {
            chan->ops->recv(chan, om, chan->arg);
        }
    }

    os_mbuf_free_chain(om);
    return;

drop:
    os_mbuf_free_chain(conn->rx_om);
    conn->rx_om = NULL;
}

/* Gives up on the channels that did not open in time */
void
ble_br_l2cap_timer(ble_npl_time_t now, int32_t *ticks)
{
    struct ble_br_l2cap_chan *chan;
    int i;

    for (i = 0; i < MYNEWT_VAL(BLE_BREDR_L2CAP_MAX_CHANS); i++) {
        chan = &ble_br_l2cap_chans[i];
        if (chan->conn == NULL) {
            continue;
        }

#if MYNEWT_VAL(BLE_BREDR_L2CAP_ERTM)
        if (chan->state == BLE_BR_L2CAP_CHAN_OPEN &&
            chan->mode == BLE_BR_L2CAP_MODE_ERTM) {
            ble_br_l2cap_ertm_timer(chan, now, ticks);
            continue;
        }
#endif

        if (chan->state == BLE_BR_L2CAP_CHAN_OPEN ||
            !ble_br_hs_expired(chan->exp, now, ticks)) {
            continue;
        }

#if MYNEWT_VAL(BLE_BREDR_L2CAP_ERTM)
        /* A peer that does not tell its features has none */
        if (chan->flags & BLE_BR_L2CAP_CHAN_F_WAIT_INFO) {
            ble_br_l2cap_info_done(chan->conn, 0);
            continue;
        }
#endif

        ble_br_l2cap_chan_drop(chan, BLE_HS_ETIMEOUT);
    }
}

void
ble_br_l2cap_conn_broken(struct ble_br_conn *conn)
{
    struct ble_br_l2cap_chan *chan;
    int i;

    for (i = 0; i < MYNEWT_VAL(BLE_BREDR_L2CAP_MAX_CHANS); i++) {
        chan = &ble_br_l2cap_chans[i];
        if (chan->conn == conn) {
            ble_br_l2cap_chan_close(chan, BLE_HS_ENOTCONN);
        }
    }
}

int
ble_br_l2cap_server_register(struct ble_br_l2cap_server *server)
{
    SLIST_INSERT_HEAD(&ble_br_l2cap_servers, server, next);

    return 0;
}

int
ble_br_l2cap_connect(uint16_t conn_handle, uint16_t psm, uint8_t mode,
                     const struct ble_br_l2cap_chan_ops *ops, void *arg,
                     struct ble_br_l2cap_chan **out_chan)
{
    struct ble_br_l2cap_conn_req req;
    struct ble_br_l2cap_chan *chan;
    struct ble_br_conn *conn;
    int rc;

#if !MYNEWT_VAL(BLE_BREDR_L2CAP_ERTM)
    if ((mode & BLE_BR_L2CAP_MODE_MASK) == BLE_BR_L2CAP_MODE_ERTM_MANDATORY) {
        return BLE_HS_ENOTSUP;
    }
#endif

    conn = ble_br_conn_find(conn_handle);
    if (conn == NULL) {
        return BLE_HS_ENOTCONN;
    }

    chan = ble_br_l2cap_chan_alloc(conn, psm, mode);
    if (chan == NULL) {
        return BLE_HS_ENOMEM;
    }

    chan->ops = ops;
    chan->arg = arg;
    chan->state = BLE_BR_L2CAP_CHAN_CONNECTING;
    chan->ident = ble_br_l2cap_next_ident(conn);

    req.psm = htole16(psm);
    req.scid = htole16(chan->scid);

    rc = ble_br_l2cap_sig_tx(conn, BLE_BR_L2CAP_SIG_CONN_REQ, chan->ident,
                             &req, sizeof(req));
    if (rc != 0) {
        ble_br_l2cap_chan_free(chan);
        return rc;
    }

    if (out_chan != NULL) {
        *out_chan = chan;
    }

    return 0;
}

/* The owner is not told: it asked */
int
ble_br_l2cap_disconnect(struct ble_br_l2cap_chan *chan)
{
    struct ble_br_l2cap_disconn req;
    struct ble_br_conn *conn = chan->conn;

    if (conn == NULL) {
        return BLE_HS_ENOTCONN;
    }

    ble_br_l2cap_chan_free(chan);

    /* The peer has no channel yet; it is told if it answers with one */
    if (chan->state == BLE_BR_L2CAP_CHAN_CONNECTING) {
        return 0;
    }

    /* The peer still waits for the final answer to its request */
    if (chan->state == BLE_BR_L2CAP_CHAN_WAIT_ENC) {
        ble_br_l2cap_conn_rsp_tx(conn, chan->ident, 0, chan->dcid,
                                 BLE_BR_L2CAP_CONN_SECURITY_BLOCK, 0);
        return 0;
    }

    req.dcid = htole16(chan->dcid);
    req.scid = htole16(chan->scid);

    return ble_br_l2cap_sig_tx(conn, BLE_BR_L2CAP_SIG_DISCONN_REQ,
                               ble_br_l2cap_next_ident(conn), &req, sizeof(req));
}

int
ble_br_l2cap_send(struct ble_br_l2cap_chan *chan, struct os_mbuf *om)
{
    if (chan->conn == NULL || chan->state != BLE_BR_L2CAP_CHAN_OPEN ||
        OS_MBUF_PKTLEN(om) > chan->peer_mtu) {
        os_mbuf_free_chain(om);
        return BLE_HS_EINVAL;
    }

#if MYNEWT_VAL(BLE_BREDR_L2CAP_ERTM)
    if (chan->mode == BLE_BR_L2CAP_MODE_ERTM) {
        return ble_br_l2cap_ertm_send(chan, om);
    }
#endif

    return ble_br_l2cap_tx(chan->conn, chan->dcid, om);
}

uint16_t
ble_br_l2cap_chan_conn_handle(const struct ble_br_l2cap_chan *chan)
{
    return chan->conn != NULL ? chan->conn->handle : BLE_HS_CONN_HANDLE_NONE;
}

uint16_t
ble_br_l2cap_chan_peer_mtu(const struct ble_br_l2cap_chan *chan)
{
    return chan->peer_mtu;
}

uint8_t
ble_br_l2cap_chan_mode(const struct ble_br_l2cap_chan *chan)
{
    return chan->mode;
}

void
ble_br_l2cap_init(void)
{
    memset(ble_br_l2cap_chans, 0, sizeof(ble_br_l2cap_chans));
    ble_br_l2cap_next_cid = BLE_BR_L2CAP_CID_DYN_MIN;
    SLIST_INIT(&ble_br_l2cap_servers);
#if MYNEWT_VAL(BLE_BREDR_L2CAP_ERTM)
    ble_br_l2cap_ertm_init();
#endif
}

bool
ble_br_l2cap_conn_has_chans(const struct ble_br_conn *conn)
{
    int i;

    for (i = 0; i < MYNEWT_VAL(BLE_BREDR_L2CAP_MAX_CHANS); i++) {
        if (ble_br_l2cap_chans[i].conn == conn) {
            return true;
        }
    }

    return false;
}

#endif
