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

#if MYNEWT_VAL(BLE_BREDR_L2CAP_ERTM)

#include <string.h>
#include "os/os.h"
#include "mem/mem.h"
#include "ble_hs_priv.h"
#include "ble_br_priv.h"
#include "ble_br_l2cap_priv.h"

/*
 * Enhanced Retransmission Mode with the 16-bit control field. An SDU goes
 * to the owner of the channel as soon as its last I-frame is in, so the
 * host is never busy: it takes RNR and SREJ but sends neither, and asks
 * for what it missed with REJ.
 */

#define BLE_BR_L2CAP_ERTM_CTRL_SZ    2
#define BLE_BR_L2CAP_ERTM_SDU_LEN_SZ 2
#define BLE_BR_L2CAP_ERTM_FCS_SZ     2

/* Control field; TxSeq and SAR in I-frames, the function and P in S-frames */
#define BLE_BR_L2CAP_ERTM_CTRL_SFRAME        0x0001
#define BLE_BR_L2CAP_ERTM_CTRL_TX_SEQ_SHIFT  1
#define BLE_BR_L2CAP_ERTM_CTRL_S_SHIFT       2
#define BLE_BR_L2CAP_ERTM_CTRL_S_MASK        0x03
#define BLE_BR_L2CAP_ERTM_CTRL_POLL          0x0010
#define BLE_BR_L2CAP_ERTM_CTRL_FINAL         0x0080
#define BLE_BR_L2CAP_ERTM_CTRL_REQ_SEQ_SHIFT 8
#define BLE_BR_L2CAP_ERTM_CTRL_SAR_SHIFT     14

#define BLE_BR_L2CAP_ERTM_SEQ_MASK 0x3f

#define BLE_BR_L2CAP_ERTM_S_RR   0
#define BLE_BR_L2CAP_ERTM_S_REJ  1
#define BLE_BR_L2CAP_ERTM_S_RNR  2
#define BLE_BR_L2CAP_ERTM_S_SREJ 3

#define BLE_BR_L2CAP_ERTM_SAR_UNSEGMENTED 0
#define BLE_BR_L2CAP_ERTM_SAR_START       1
#define BLE_BR_L2CAP_ERTM_SAR_END         2
#define BLE_BR_L2CAP_ERTM_SAR_CONTINUE    3

/* A poll waits for its answer: no new I-frame goes out meanwhile */
#define BLE_BR_L2CAP_ERTM_F_WAIT_F 0x01
/* The peer sent RNR */
#define BLE_BR_L2CAP_ERTM_F_REMOTE_BUSY 0x02
/* A REJ waits for the I-frame it asked for */
#define BLE_BR_L2CAP_ERTM_F_REJ_SENT 0x04
/* A REJ or SREJ was acted on while a poll waits for its answer */
#define BLE_BR_L2CAP_ERTM_F_REJ_ACTIONED  0x08
#define BLE_BR_L2CAP_ERTM_F_SREJ_ACTIONED 0x10
/* An I-frame came in that no frame acknowledged yet */
#define BLE_BR_L2CAP_ERTM_F_ACK_PENDING   0x20
#define BLE_BR_L2CAP_ERTM_F_RETRANS_TIMER 0x40
#define BLE_BR_L2CAP_ERTM_F_MONITOR_TIMER 0x80

static struct ble_br_l2cap_ertm ble_br_l2cap_ertm_chans[MYNEWT_VAL(BLE_BREDR_L2CAP_ERTM_MAX_CHANS)];

/* CRC-16 with polynomial x^16 + x^15 + x^2 + 1, least significant bit first */
static uint16_t
ble_br_l2cap_ertm_crc(uint16_t crc, const uint8_t *data, uint16_t len)
{
    static const uint16_t table[16] = {
        0x0000, 0xcc01, 0xd801, 0x1400, 0xf001, 0x3c00, 0x2800, 0xe401,
        0xa001, 0x6c00, 0x7800, 0xb401, 0x5000, 0x9c01, 0x8801, 0x4400,
    };

    while (len-- > 0) {
        crc = (crc >> 4) ^ table[(crc ^ *data) & 0x0f];
        crc = (crc >> 4) ^ table[(crc ^ (*data >> 4)) & 0x0f];
        data++;
    }

    return crc;
}

/* The FCS of a frame: over its basic header and the len bytes that follow */
static uint16_t
ble_br_l2cap_ertm_fcs(uint16_t cid, uint16_t pdu_len, const struct os_mbuf *om,
                      uint16_t len)
{
    uint8_t hdr[BLE_L2CAP_HDR_SZ];
    uint16_t chunk;
    uint16_t crc;

    put_le16(&hdr[0], pdu_len);
    put_le16(&hdr[2], cid);
    crc = ble_br_l2cap_ertm_crc(0, hdr, sizeof(hdr));

    for (; om != NULL && len > 0; om = SLIST_NEXT(om, om_next)) {
        chunk = BLE_BR_MIN(om->om_len, len);
        crc = ble_br_l2cap_ertm_crc(crc, om->om_data, chunk);
        len -= chunk;
    }

    return crc;
}

static void
ble_br_l2cap_ertm_retrans_start(struct ble_br_l2cap_ertm *ertm)
{
    if (ertm->flags & BLE_BR_L2CAP_ERTM_F_MONITOR_TIMER) {
        return;
    }

    ertm->retrans_exp = ble_br_hs_deadline(BLE_BR_L2CAP_ERTM_RETRANS_TIMEOUT);
    ertm->flags |= BLE_BR_L2CAP_ERTM_F_RETRANS_TIMER;
}

/* Sends a frame less its FCS, which is consumed in any case */
static void
ble_br_l2cap_ertm_frame_tx(struct ble_br_l2cap_chan *chan, struct os_mbuf *om)
{
    struct ble_br_l2cap_ertm *ertm = chan->ertm;
    uint8_t fcs[BLE_BR_L2CAP_ERTM_FCS_SZ];
    uint16_t len;

    if (ertm->fcs) {
        len = OS_MBUF_PKTLEN(om);
        put_le16(fcs, ble_br_l2cap_ertm_fcs(chan->dcid, len + sizeof(fcs), om, len));
        if (os_mbuf_append(om, fcs, sizeof(fcs)) != 0) {
            os_mbuf_free_chain(om);
            return;
        }
    }

    /* Any frame tells the peer what came in */
    ertm->flags &= ~BLE_BR_L2CAP_ERTM_F_ACK_PENDING;

    ble_br_l2cap_tx(chan->conn, chan->dcid, om);
}

/* Sends an S-frame; pf is the poll or the final bit, if any */
static void
ble_br_l2cap_ertm_sframe_tx(struct ble_br_l2cap_chan *chan, uint8_t s, uint16_t pf)
{
    uint8_t ctrl[BLE_BR_L2CAP_ERTM_CTRL_SZ];
    struct os_mbuf *om;

    om = ble_br_l2cap_alloc();
    if (om == NULL) {
        return;
    }

    put_le16(ctrl, BLE_BR_L2CAP_ERTM_CTRL_SFRAME | pf |
                       (s << BLE_BR_L2CAP_ERTM_CTRL_S_SHIFT) |
                       (chan->ertm->expected_tx_seq
                        << BLE_BR_L2CAP_ERTM_CTRL_REQ_SEQ_SHIFT));
    if (os_mbuf_append(om, ctrl, sizeof(ctrl)) != 0) {
        os_mbuf_free_chain(om);
        return;
    }

    ble_br_l2cap_ertm_frame_tx(chan, om);
}

/*
 * Sends a copy of a queued I-frame. One that cannot be sent for lack of
 * buffers counts as lost: the peer is asked about it once the timer expires.
 */
static void
ble_br_l2cap_ertm_iframe_tx(struct ble_br_l2cap_chan *chan,
                            const struct os_mbuf *frame, uint8_t tx_seq, uint16_t f)
{
    uint8_t ctrl[BLE_BR_L2CAP_ERTM_CTRL_SZ];
    struct os_mbuf *om;

    om = ble_br_l2cap_alloc();
    if (om == NULL) {
        return;
    }

    if (os_mbuf_appendfrom(om, frame, 0, OS_MBUF_PKTLEN(frame)) != 0) {
        os_mbuf_free_chain(om);
        return;
    }

    /* The queued frame has the SAR bits */
    os_mbuf_copydata(om, 0, sizeof(ctrl), ctrl);
    put_le16(ctrl, get_le16(ctrl) | f |
                       (tx_seq << BLE_BR_L2CAP_ERTM_CTRL_TX_SEQ_SHIFT) |
                       (chan->ertm->expected_tx_seq
                        << BLE_BR_L2CAP_ERTM_CTRL_REQ_SEQ_SHIFT));
    os_mbuf_copyinto(om, 0, ctrl, sizeof(ctrl));

    ble_br_l2cap_ertm_frame_tx(chan, om);
}

static struct os_mbuf_pkthdr *
ble_br_l2cap_ertm_txq_get(struct ble_br_l2cap_ertm *ertm, uint8_t idx)
{
    struct os_mbuf_pkthdr *omp;

    STAILQ_FOREACH(omp, &ertm->txq, omp_next) {
        if (idx-- == 0) {
            break;
        }
    }

    return omp;
}

/*
 * Sends the I-frames that wait, as far as the window of the peer goes; the
 * first one takes the final bit, if given. Tells how many went out.
 */
static int
ble_br_l2cap_ertm_tx_pending(struct ble_br_l2cap_chan *chan, uint16_t f)
{
    struct ble_br_l2cap_ertm *ertm = chan->ertm;
    struct os_mbuf_pkthdr *omp;
    uint8_t tx_seq;
    int count;

    if (ertm->flags & (BLE_BR_L2CAP_ERTM_F_WAIT_F | BLE_BR_L2CAP_ERTM_F_REMOTE_BUSY)) {
        return 0;
    }

    count = 0;
    omp = ble_br_l2cap_ertm_txq_get(ertm, ertm->unacked);
    while (omp != NULL && ertm->unacked < ertm->tx_window) {
        tx_seq = ertm->next_tx_seq;
        ertm->next_tx_seq = (tx_seq + 1) & BLE_BR_L2CAP_ERTM_SEQ_MASK;
        ertm->tx_retries[ertm->unacked++] = 1;

        ble_br_l2cap_ertm_iframe_tx(chan, OS_MBUF_PKTHDR_TO_MBUF(omp), tx_seq,
                                    count == 0 ? f : 0);
        count++;

        omp = STAILQ_NEXT(omp, omp_next);
    }

    if (count > 0) {
        ble_br_l2cap_ertm_retrans_start(ertm);
    }

    return count;
}

/*
 * Sends count unacknowledged I-frames again, from the one at idx; the first
 * one takes the final bit, if given. False if the channel was given up, for
 * a frame went out as often as the peer allows.
 */
static bool
ble_br_l2cap_ertm_retransmit(struct ble_br_l2cap_chan *chan, uint8_t idx,
                             uint8_t count, uint16_t f)
{
    struct ble_br_l2cap_ertm *ertm = chan->ertm;
    struct os_mbuf_pkthdr *omp;

    if ((ertm->flags & BLE_BR_L2CAP_ERTM_F_REMOTE_BUSY) || count == 0) {
        return true;
    }

    omp = ble_br_l2cap_ertm_txq_get(ertm, idx);
    for (; count > 0 && omp != NULL; count--, idx++) {
        if (ertm->max_transmit != 0 && ertm->tx_retries[idx] >= ertm->max_transmit) {
            ble_br_l2cap_chan_drop(chan, BLE_HS_ETIMEOUT);
            return false;
        }
        if (ertm->tx_retries[idx] < UINT8_MAX) {
            ertm->tx_retries[idx]++;
        }

        ble_br_l2cap_ertm_iframe_tx(
            chan, OS_MBUF_PKTHDR_TO_MBUF(omp),
            (ertm->expected_ack_seq + idx) & BLE_BR_L2CAP_ERTM_SEQ_MASK, f);
        f = 0;

        omp = STAILQ_NEXT(omp, omp_next);
    }

    if (!(ertm->flags & BLE_BR_L2CAP_ERTM_F_RETRANS_TIMER)) {
        ble_br_l2cap_ertm_retrans_start(ertm);
    }

    return true;
}

/* The answer to a poll came, if the final bit is set and one was awaited */
static void
ble_br_l2cap_ertm_rx_final(struct ble_br_l2cap_ertm *ertm, uint16_t f)
{
    if (!f || !(ertm->flags & BLE_BR_L2CAP_ERTM_F_WAIT_F)) {
        return;
    }

    ertm->flags &= ~(BLE_BR_L2CAP_ERTM_F_WAIT_F | BLE_BR_L2CAP_ERTM_F_MONITOR_TIMER);
    if (ertm->unacked > 0) {
        ble_br_l2cap_ertm_retrans_start(ertm);
    }
}

/* Takes the acknowledgement in a frame, which was checked, and its final bit */
static void
ble_br_l2cap_ertm_rx_ack(struct ble_br_l2cap_ertm *ertm, uint8_t req_seq, uint16_t f)
{
    struct os_mbuf_pkthdr *omp;
    uint8_t count;
    uint8_t i;

    count = (req_seq - ertm->expected_ack_seq) & BLE_BR_L2CAP_ERTM_SEQ_MASK;
    for (i = 0; i < count; i++) {
        omp = STAILQ_FIRST(&ertm->txq);
        STAILQ_REMOVE_HEAD(&ertm->txq, omp_next);
        os_mbuf_free_chain(OS_MBUF_PKTHDR_TO_MBUF(omp));
    }

    ertm->unacked -= count;
    memmove(ertm->tx_retries, &ertm->tx_retries[count], ertm->unacked);
    ertm->expected_ack_seq = req_seq;

    if (ertm->unacked == 0) {
        ertm->flags &= ~BLE_BR_L2CAP_ERTM_F_RETRANS_TIMER;
    }

    ble_br_l2cap_ertm_rx_final(ertm, f);
}

/* The peer takes I-frames again, if it did not */
static void
ble_br_l2cap_ertm_remote_ready(struct ble_br_l2cap_ertm *ertm)
{
    if ((ertm->flags & BLE_BR_L2CAP_ERTM_F_REMOTE_BUSY) && ertm->unacked > 0) {
        ble_br_l2cap_ertm_retrans_start(ertm);
    }

    ertm->flags &= ~BLE_BR_L2CAP_ERTM_F_REMOTE_BUSY;
}

/*
 * The answer to a poll makes what is not acknowledged go out again, unless
 * a REJ did meanwhile. False if the channel was given up.
 */
static bool
ble_br_l2cap_ertm_final_retransmit(struct ble_br_l2cap_chan *chan)
{
    struct ble_br_l2cap_ertm *ertm = chan->ertm;

    if (ertm->flags & BLE_BR_L2CAP_ERTM_F_REJ_ACTIONED) {
        ertm->flags &= ~BLE_BR_L2CAP_ERTM_F_REJ_ACTIONED;
        return true;
    }

    return ble_br_l2cap_ertm_retransmit(chan, 0, ertm->unacked, 0);
}

/*
 * Takes an I-frame that came in sequence, which is consumed: its SDU goes
 * to the owner once it is whole. False if the channel is gone.
 */
static bool
ble_br_l2cap_ertm_rx_sdu(struct ble_br_l2cap_chan *chan, uint8_t sar,
                         struct os_mbuf *om)
{
    struct ble_br_l2cap_ertm *ertm = chan->ertm;
    uint8_t sdu_len[BLE_BR_L2CAP_ERTM_SDU_LEN_SZ];

    switch (sar) {
    case BLE_BR_L2CAP_ERTM_SAR_UNSEGMENTED:
        if (ertm->rx_sdu != NULL ||
            OS_MBUF_PKTLEN(om) > MYNEWT_VAL(BLE_BREDR_L2CAP_MTU)) {
            goto invalid;
        }
        break;

    case BLE_BR_L2CAP_ERTM_SAR_START:
        if (ertm->rx_sdu != NULL ||
            os_mbuf_copydata(om, 0, sizeof(sdu_len), sdu_len) != 0) {
            goto invalid;
        }
        os_mbuf_adj(om, sizeof(sdu_len));

        /* More has to follow */
        if (get_le16(sdu_len) > MYNEWT_VAL(BLE_BREDR_L2CAP_MTU) ||
            OS_MBUF_PKTLEN(om) >= get_le16(sdu_len)) {
            goto invalid;
        }

        ertm->rx_sdu = om;
        ertm->rx_sdu_len = get_le16(sdu_len);
        return true;

    default:
        if (ertm->rx_sdu == NULL) {
            goto invalid;
        }
        os_mbuf_concat(ertm->rx_sdu, om);
        om = NULL;

        if (sar == BLE_BR_L2CAP_ERTM_SAR_CONTINUE) {
            if (OS_MBUF_PKTLEN(ertm->rx_sdu) >= ertm->rx_sdu_len) {
                goto invalid;
            }
            return true;
        }

        if (OS_MBUF_PKTLEN(ertm->rx_sdu) != ertm->rx_sdu_len) {
            goto invalid;
        }
        om = ertm->rx_sdu;
        ertm->rx_sdu = NULL;
        break;
    }

    chan->ops->recv(chan, om, chan->arg);
    os_mbuf_free_chain(om);

    /* The owner may have closed the channel */
    return chan->conn != NULL && chan->state == BLE_BR_L2CAP_CHAN_OPEN;

invalid:
    os_mbuf_free_chain(om);
    ble_br_l2cap_chan_drop(chan, BLE_HS_EBADDATA);

    return false;
}

/* Takes an I-frame, which is consumed. False if the channel is gone. */
static bool
ble_br_l2cap_ertm_rx_iframe(struct ble_br_l2cap_chan *chan, uint16_t ctrl,
                            struct os_mbuf *om)
{
    struct ble_br_l2cap_ertm *ertm = chan->ertm;
    uint16_t max_len;
    uint16_t f;
    uint8_t req_seq;
    uint8_t tx_seq;
    uint8_t sar;
    uint8_t off;

    tx_seq = (ctrl >> BLE_BR_L2CAP_ERTM_CTRL_TX_SEQ_SHIFT) & BLE_BR_L2CAP_ERTM_SEQ_MASK;
    req_seq = (ctrl >> BLE_BR_L2CAP_ERTM_CTRL_REQ_SEQ_SHIFT) & BLE_BR_L2CAP_ERTM_SEQ_MASK;
    sar = ctrl >> BLE_BR_L2CAP_ERTM_CTRL_SAR_SHIFT;
    f = ctrl & BLE_BR_L2CAP_ERTM_CTRL_FINAL;

    max_len = BLE_BR_L2CAP_ERTM_MPS;
    if (sar == BLE_BR_L2CAP_ERTM_SAR_START) {
        max_len += BLE_BR_L2CAP_ERTM_SDU_LEN_SZ;
    }
    if (OS_MBUF_PKTLEN(om) > max_len) {
        goto invalid;
    }

    /* A final bit that answers no poll */
    if (f && !(ertm->flags & BLE_BR_L2CAP_ERTM_F_WAIT_F)) {
        os_mbuf_free_chain(om);
        return true;
    }

    /* Only what was sent can be acknowledged */
    if (((req_seq - ertm->expected_ack_seq) & BLE_BR_L2CAP_ERTM_SEQ_MASK) >
        ertm->unacked) {
        goto invalid;
    }

    off = (tx_seq - ertm->expected_tx_seq) & BLE_BR_L2CAP_ERTM_SEQ_MASK;
    if (off == 0) {
        ertm->expected_tx_seq = (tx_seq + 1) & BLE_BR_L2CAP_ERTM_SEQ_MASK;
        ertm->flags &= ~BLE_BR_L2CAP_ERTM_F_REJ_SENT;
        ertm->flags |= BLE_BR_L2CAP_ERTM_F_ACK_PENDING;

        ble_br_l2cap_ertm_rx_ack(ertm, req_seq, f);
        if (f && !ble_br_l2cap_ertm_final_retransmit(chan)) {
            os_mbuf_free_chain(om);
            return false;
        }

        return ble_br_l2cap_ertm_rx_sdu(chan, sar, om);
    }

    os_mbuf_free_chain(om);

    if (off < MYNEWT_VAL(BLE_BREDR_L2CAP_ERTM_RX_WINDOW)) {
        /* Frames are missing: they are asked for, once */
        ble_br_l2cap_ertm_rx_ack(ertm, req_seq, f);
        if (!(ertm->flags & BLE_BR_L2CAP_ERTM_F_REJ_SENT)) {
            ertm->flags |= BLE_BR_L2CAP_ERTM_F_REJ_SENT;
            ble_br_l2cap_ertm_sframe_tx(chan, BLE_BR_L2CAP_ERTM_S_REJ, 0);
        }
    } else if (BLE_BR_L2CAP_ERTM_SEQ_MASK + 1 - off <=
                   MYNEWT_VAL(BLE_BREDR_L2CAP_ERTM_RX_WINDOW) &&
               !(ertm->flags & BLE_BR_L2CAP_ERTM_F_REJ_SENT)) {
        /* A frame that came already */
        ble_br_l2cap_ertm_rx_ack(ertm, req_seq, f);
    }

    return true;

invalid:
    os_mbuf_free_chain(om);
    ble_br_l2cap_chan_drop(chan, BLE_HS_EBADDATA);

    return false;
}

/* Takes an S-frame. False if the channel is gone. */
static bool
ble_br_l2cap_ertm_rx_sframe(struct ble_br_l2cap_chan *chan, uint16_t ctrl)
{
    struct ble_br_l2cap_ertm *ertm = chan->ertm;
    uint8_t req_seq;
    uint16_t f;
    uint16_t p;
    uint8_t idx;
    uint8_t s;

    s = (ctrl >> BLE_BR_L2CAP_ERTM_CTRL_S_SHIFT) & BLE_BR_L2CAP_ERTM_CTRL_S_MASK;
    req_seq = (ctrl >> BLE_BR_L2CAP_ERTM_CTRL_REQ_SEQ_SHIFT) & BLE_BR_L2CAP_ERTM_SEQ_MASK;
    p = ctrl & BLE_BR_L2CAP_ERTM_CTRL_POLL;
    f = ctrl & BLE_BR_L2CAP_ERTM_CTRL_FINAL;

    /* Both bits at once, or a final bit that answers no poll */
    if ((p && f) || (f && !(ertm->flags & BLE_BR_L2CAP_ERTM_F_WAIT_F))) {
        return true;
    }

    idx = (req_seq - ertm->expected_ack_seq) & BLE_BR_L2CAP_ERTM_SEQ_MASK;

    switch (s) {
    case BLE_BR_L2CAP_ERTM_S_RR:
        if (idx > ertm->unacked) {
            goto invalid;
        }

        if (p) {
            /* I-frames answer the poll, if some wait */
            ble_br_l2cap_ertm_rx_ack(ertm, req_seq, 0);
            ble_br_l2cap_ertm_remote_ready(ertm);
            if (ble_br_l2cap_ertm_tx_pending(chan, BLE_BR_L2CAP_ERTM_CTRL_FINAL) == 0) {
                ble_br_l2cap_ertm_sframe_tx(chan, BLE_BR_L2CAP_ERTM_S_RR,
                                            BLE_BR_L2CAP_ERTM_CTRL_FINAL);
            }
        } else if (f) {
            ertm->flags &= ~BLE_BR_L2CAP_ERTM_F_REMOTE_BUSY;
            ble_br_l2cap_ertm_rx_ack(ertm, req_seq, f);
            return ble_br_l2cap_ertm_final_retransmit(chan);
        } else {
            ble_br_l2cap_ertm_rx_ack(ertm, req_seq, 0);
            ble_br_l2cap_ertm_remote_ready(ertm);
        }
        break;

    case BLE_BR_L2CAP_ERTM_S_RNR:
        if (idx > ertm->unacked) {
            goto invalid;
        }

        ertm->flags |= BLE_BR_L2CAP_ERTM_F_REMOTE_BUSY;
        ble_br_l2cap_ertm_rx_ack(ertm, req_seq, f);
        ertm->flags &= ~BLE_BR_L2CAP_ERTM_F_RETRANS_TIMER;

        if (p) {
            ble_br_l2cap_ertm_sframe_tx(chan, BLE_BR_L2CAP_ERTM_S_RR,
                                        BLE_BR_L2CAP_ERTM_CTRL_FINAL);
        } else if (ertm->flags & BLE_BR_L2CAP_ERTM_F_REJ_SENT) {
            ble_br_l2cap_ertm_sframe_tx(chan, BLE_BR_L2CAP_ERTM_S_RR, 0);
        }
        break;

    default:
        /* The frame asked for has to be one that waits for its acknowledgement */
        if (idx >= ertm->unacked) {
            goto invalid;
        }
        if (ertm->max_transmit != 0 && ertm->tx_retries[idx] >= ertm->max_transmit) {
            ble_br_l2cap_chan_drop(chan, BLE_HS_ETIMEOUT);
            return false;
        }

        ertm->flags &= ~BLE_BR_L2CAP_ERTM_F_REMOTE_BUSY;

        if (s == BLE_BR_L2CAP_ERTM_S_REJ) {
            ble_br_l2cap_ertm_rx_ack(ertm, req_seq, f);
            if (f) {
                return ble_br_l2cap_ertm_final_retransmit(chan);
            }

            if (!ble_br_l2cap_ertm_retransmit(chan, 0, ertm->unacked,
                                              p ? BLE_BR_L2CAP_ERTM_CTRL_FINAL : 0)) {
                return false;
            }
            if (ertm->flags & BLE_BR_L2CAP_ERTM_F_WAIT_F) {
                ertm->flags |= BLE_BR_L2CAP_ERTM_F_REJ_ACTIONED;
            }
            break;
        }

        /* SREJ acknowledges what came before only with the poll bit */
        if (p) {
            ble_br_l2cap_ertm_rx_ack(ertm, req_seq, 0);
            idx = 0;
        } else {
            ble_br_l2cap_ertm_rx_final(ertm, f);
            if (f && (ertm->flags & BLE_BR_L2CAP_ERTM_F_SREJ_ACTIONED) &&
                ertm->srej_req_seq == req_seq) {
                ertm->flags &= ~BLE_BR_L2CAP_ERTM_F_SREJ_ACTIONED;
                break;
            }
        }

        if (!ble_br_l2cap_ertm_retransmit(chan, idx, 1,
                                          p ? BLE_BR_L2CAP_ERTM_CTRL_FINAL : 0)) {
            return false;
        }
        if (!f && (ertm->flags & BLE_BR_L2CAP_ERTM_F_WAIT_F)) {
            ertm->flags |= BLE_BR_L2CAP_ERTM_F_SREJ_ACTIONED;
            ertm->srej_req_seq = req_seq;
        }
        break;
    }

    return true;

invalid:
    ble_br_l2cap_chan_drop(chan, BLE_HS_EBADDATA);

    return false;
}

void
ble_br_l2cap_ertm_rx(struct ble_br_l2cap_chan *chan, struct os_mbuf *om)
{
    struct ble_br_l2cap_ertm *ertm = chan->ertm;
    uint8_t buf[BLE_BR_L2CAP_ERTM_CTRL_SZ];
    uint16_t len;
    bool open;

    len = OS_MBUF_PKTLEN(om);
    if (len < BLE_BR_L2CAP_ERTM_CTRL_SZ + (ertm->fcs ? BLE_BR_L2CAP_ERTM_FCS_SZ : 0)) {
        goto invalid;
    }

    /* A frame with a wrong FCS is as good as lost */
    if (ertm->fcs) {
        len -= BLE_BR_L2CAP_ERTM_FCS_SZ;
        os_mbuf_copydata(om, len, sizeof(buf), buf);
        if (get_le16(buf) !=
            ble_br_l2cap_ertm_fcs(chan->scid, OS_MBUF_PKTLEN(om), om, len)) {
            os_mbuf_free_chain(om);
            return;
        }
        os_mbuf_adj(om, -BLE_BR_L2CAP_ERTM_FCS_SZ);
    }

    os_mbuf_copydata(om, 0, sizeof(buf), buf);
    os_mbuf_adj(om, sizeof(buf));

    if (get_le16(buf) & BLE_BR_L2CAP_ERTM_CTRL_SFRAME) {
        if (len != BLE_BR_L2CAP_ERTM_CTRL_SZ) {
            goto invalid;
        }
        os_mbuf_free_chain(om);
        open = ble_br_l2cap_ertm_rx_sframe(chan, get_le16(buf));
    } else {
        open = ble_br_l2cap_ertm_rx_iframe(chan, get_le16(buf), om);
    }

    if (!open) {
        return;
    }

    /* What the frame let go out, then the acknowledgement if still owed */
    ble_br_l2cap_ertm_tx_pending(chan, 0);
    if (ertm->flags & BLE_BR_L2CAP_ERTM_F_ACK_PENDING) {
        ble_br_l2cap_ertm_sframe_tx(chan, BLE_BR_L2CAP_ERTM_S_RR, 0);
    }
    return;

invalid:
    os_mbuf_free_chain(om);
    ble_br_l2cap_chan_drop(chan, BLE_HS_EBADDATA);
}

static struct os_mbuf *
ble_br_l2cap_ertm_frag_alloc(uint16_t frag_size, void *arg)
{
    return ble_br_l2cap_alloc();
}

int
ble_br_l2cap_ertm_send(struct ble_br_l2cap_chan *chan, struct os_mbuf *om)
{
    STAILQ_HEAD(, os_mbuf_pkthdr) frames = STAILQ_HEAD_INITIALIZER(frames);
    struct ble_br_l2cap_ertm *ertm = chan->ertm;
    struct os_mbuf_pkthdr *omp;
    struct os_mbuf *frame;
    uint16_t sdu_len;
    uint8_t hdr_len;
    uint8_t sar;

    sdu_len = OS_MBUF_PKTLEN(om);
    sar = sdu_len > ertm->tx_mps ? BLE_BR_L2CAP_ERTM_SAR_START
                                 : BLE_BR_L2CAP_ERTM_SAR_UNSEGMENTED;

    /* All of the SDU is queued, or nothing */
    while (om != NULL) {
        frame = mem_split_frag(&om, ertm->tx_mps, ble_br_l2cap_ertm_frag_alloc, NULL);
        if (frame == NULL) {
            goto err;
        }

        if (om == NULL && sar != BLE_BR_L2CAP_ERTM_SAR_UNSEGMENTED) {
            sar = BLE_BR_L2CAP_ERTM_SAR_END;
        }

        hdr_len = BLE_BR_L2CAP_ERTM_CTRL_SZ;
        if (sar == BLE_BR_L2CAP_ERTM_SAR_START) {
            hdr_len += BLE_BR_L2CAP_ERTM_SDU_LEN_SZ;
        }
        frame = os_mbuf_prepend_pullup(frame, hdr_len);
        if (frame == NULL) {
            goto err;
        }

        put_le16(frame->om_data, sar << BLE_BR_L2CAP_ERTM_CTRL_SAR_SHIFT);
        if (sar == BLE_BR_L2CAP_ERTM_SAR_START) {
            put_le16(frame->om_data + BLE_BR_L2CAP_ERTM_CTRL_SZ, sdu_len);
            sar = BLE_BR_L2CAP_ERTM_SAR_CONTINUE;
        }

        STAILQ_INSERT_TAIL(&frames, OS_MBUF_PKTHDR(frame), omp_next);
    }

    STAILQ_CONCAT(&ertm->txq, &frames);
    ble_br_l2cap_ertm_tx_pending(chan, 0);

    return 0;

err:
    os_mbuf_free_chain(om);
    while ((omp = STAILQ_FIRST(&frames)) != NULL) {
        STAILQ_REMOVE_HEAD(&frames, omp_next);
        os_mbuf_free_chain(OS_MBUF_PKTHDR_TO_MBUF(omp));
    }

    return BLE_HS_ENOMEM;
}

/* Asks the peer what it got; I-frames wait for its answer */
static void
ble_br_l2cap_ertm_poll_tx(struct ble_br_l2cap_chan *chan)
{
    struct ble_br_l2cap_ertm *ertm = chan->ertm;

    ble_br_l2cap_ertm_sframe_tx(chan, BLE_BR_L2CAP_ERTM_S_RR,
                                BLE_BR_L2CAP_ERTM_CTRL_POLL);

    ertm->monitor_exp = ble_br_hs_deadline(BLE_BR_L2CAP_ERTM_MONITOR_TIMEOUT);
    ertm->flags |= BLE_BR_L2CAP_ERTM_F_WAIT_F | BLE_BR_L2CAP_ERTM_F_MONITOR_TIMER;
}

void
ble_br_l2cap_ertm_timer(struct ble_br_l2cap_chan *chan, ble_npl_time_t now,
                        int32_t *ticks)
{
    struct ble_br_l2cap_ertm *ertm = chan->ertm;

    if ((ertm->flags & BLE_BR_L2CAP_ERTM_F_RETRANS_TIMER) &&
        ble_br_hs_expired(ertm->retrans_exp, now, ticks)) {
        /* No acknowledgement came for an I-frame */
        ertm->flags &= ~BLE_BR_L2CAP_ERTM_F_RETRANS_TIMER;
        ertm->retry_count = 1;
        ble_br_l2cap_ertm_poll_tx(chan);
    } else if ((ertm->flags & BLE_BR_L2CAP_ERTM_F_MONITOR_TIMER) &&
               ble_br_hs_expired(ertm->monitor_exp, now, ticks)) {
        /* No answer came to a poll */
        if (ertm->max_transmit != 0 && ertm->retry_count >= ertm->max_transmit) {
            ble_br_l2cap_chan_drop(chan, BLE_HS_ETIMEOUT);
            return;
        }
        if (ertm->retry_count < UINT8_MAX) {
            ertm->retry_count++;
        }
        ble_br_l2cap_ertm_poll_tx(chan);
    }
}

struct ble_br_l2cap_ertm *
ble_br_l2cap_ertm_alloc(void)
{
    struct ble_br_l2cap_ertm *ertm;
    int i;

    for (i = 0; i < MYNEWT_VAL(BLE_BREDR_L2CAP_ERTM_MAX_CHANS); i++) {
        ertm = &ble_br_l2cap_ertm_chans[i];
        if (!ertm->in_use) {
            memset(ertm, 0, sizeof(*ertm));
            ertm->in_use = true;
            ertm->fcs = true;
            STAILQ_INIT(&ertm->txq);
            return ertm;
        }
    }

    return NULL;
}

void
ble_br_l2cap_ertm_free(struct ble_br_l2cap_ertm *ertm)
{
    struct os_mbuf_pkthdr *omp;

    while ((omp = STAILQ_FIRST(&ertm->txq)) != NULL) {
        STAILQ_REMOVE_HEAD(&ertm->txq, omp_next);
        os_mbuf_free_chain(OS_MBUF_PKTHDR_TO_MBUF(omp));
    }

    os_mbuf_free_chain(ertm->rx_sdu);
    ertm->rx_sdu = NULL;

    ertm->in_use = false;
}

void
ble_br_l2cap_ertm_init(void)
{
    memset(ble_br_l2cap_ertm_chans, 0, sizeof(ble_br_l2cap_ertm_chans));
}

#endif
