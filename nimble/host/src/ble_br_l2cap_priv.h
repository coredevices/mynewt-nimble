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

#ifndef H_BLE_BR_L2CAP_PRIV_
#define H_BLE_BR_L2CAP_PRIV_

#include "ble_br_priv.h"

#ifdef __cplusplus
extern "C" {
#endif

#define BLE_BR_L2CAP_CHAN_WAIT_ENC   4
#define BLE_BR_L2CAP_CHAN_CONNECTING 1
#define BLE_BR_L2CAP_CHAN_CONFIG     2
#define BLE_BR_L2CAP_CHAN_OPEN       3

#define BLE_BR_L2CAP_CHAN_F_LOCAL_CFG 0x01
#define BLE_BR_L2CAP_CHAN_F_PEER_CFG  0x02
/* The request of the peer in course named a mode */
#define BLE_BR_L2CAP_CHAN_F_PEER_RFC 0x04
/* No channel unless in enhanced retransmission mode */
#define BLE_BR_L2CAP_CHAN_F_MANDATORY 0x08
/* The request of the host waits for the features of the peer */
#define BLE_BR_L2CAP_CHAN_F_WAIT_INFO 0x10
/* Each side proposed frames with no FCS */
#define BLE_BR_L2CAP_CHAN_F_LOCAL_NO_FCS 0x20
#define BLE_BR_L2CAP_CHAN_F_PEER_NO_FCS  0x40
/* The request of the host names basic mode, which the peer insisted on */
#define BLE_BR_L2CAP_CHAN_F_RFC_BASIC 0x80

struct ble_br_l2cap_ertm;

struct ble_br_l2cap_chan {
    struct ble_br_conn *conn;
    uint16_t psm;
    uint16_t scid;
    uint16_t dcid;
    uint16_t peer_mtu;
    /* The MTU the host asks for: its own, or less if the peer says so */
    uint16_t mtu;
    /* Requests of the host sent again, for the peer refused the one before */
    uint8_t cfg_retries;
    /* Of a server that only takes links that are encrypted */
    bool encrypt;
    uint8_t state;
    uint8_t flags;
    uint8_t ident;
    /* Basic or enhanced retransmission: proposed, then in use */
    uint8_t mode;
    /* By when the channel has to be open */
    ble_npl_time_t exp;
    const struct ble_br_l2cap_chan_ops *ops;
    void *arg;
#if MYNEWT_VAL(BLE_BREDR_L2CAP_ERTM)
    struct ble_br_l2cap_ertm *ertm;
#endif
};

int ble_br_l2cap_tx(struct ble_br_conn *conn, uint16_t cid, struct os_mbuf *om);
/* Closes a channel, which the peer is told, and tells its owner */
void ble_br_l2cap_chan_drop(struct ble_br_l2cap_chan *chan, int status);

#if MYNEWT_VAL(BLE_BREDR_L2CAP_ERTM)

/* The largest I-frame payload: no SDU is larger than the MTU */
#define BLE_BR_L2CAP_ERTM_MPS                                                 \
    BLE_BR_MIN(MYNEWT_VAL(BLE_BREDR_L2CAP_ERTM_MPS), MYNEWT_VAL(BLE_BREDR_L2CAP_MTU))

/* What an I-frame has at most around its payload: control, SDU length, FCS */
#define BLE_BR_L2CAP_ERTM_OVERHEAD 6

/* Timeouts of the host, the least there may be on a link that never flushes */
#define BLE_BR_L2CAP_ERTM_RETRANS_TIMEOUT 2000
#define BLE_BR_L2CAP_ERTM_MONITOR_TIMEOUT 12000

/* State of a channel in enhanced retransmission mode */
struct ble_br_l2cap_ertm {
    bool in_use;
    bool fcs;
    uint8_t flags;

    /* What the peer takes: I-frames ahead of an acknowledgement, payload */
    uint8_t tx_window;
    uint16_t tx_mps;
    /* Times a frame goes out before the channel is given up; 0 is no limit */
    uint8_t max_transmit;

    /* Sequence numbers of the next new I-frame and of the oldest unacked */
    uint8_t next_tx_seq;
    uint8_t expected_ack_seq;
    /* I-frames sent and not acknowledged, the first ones of the queue */
    uint8_t unacked;
    uint8_t tx_retries[MYNEWT_VAL(BLE_BREDR_L2CAP_ERTM_TX_WINDOW)];
    /* Polls sent with no answer */
    uint8_t retry_count;
    uint8_t srej_req_seq;
    /* I-frames less their FCS, with only the SAR bits in the control field */
    STAILQ_HEAD(, os_mbuf_pkthdr) txq;
    ble_npl_time_t retrans_exp;
    ble_npl_time_t monitor_exp;

    uint8_t expected_tx_seq;
    /* SDU being reassembled and its announced length */
    struct os_mbuf *rx_sdu;
    uint16_t rx_sdu_len;
};

void ble_br_l2cap_ertm_init(void);
struct ble_br_l2cap_ertm *ble_br_l2cap_ertm_alloc(void);
void ble_br_l2cap_ertm_free(struct ble_br_l2cap_ertm *ertm);
/* Takes a frame, which is consumed */
void ble_br_l2cap_ertm_rx(struct ble_br_l2cap_chan *chan, struct os_mbuf *om);
/* Queues an SDU, which is consumed in any case */
int ble_br_l2cap_ertm_send(struct ble_br_l2cap_chan *chan, struct os_mbuf *om);
void ble_br_l2cap_ertm_timer(struct ble_br_l2cap_chan *chan,
                             ble_npl_time_t now, int32_t *ticks);

#endif

#ifdef __cplusplus
}
#endif

#endif
