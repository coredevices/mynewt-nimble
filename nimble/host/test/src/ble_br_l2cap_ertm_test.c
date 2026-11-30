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

#include <string.h>
#include "testutil/testutil.h"
#include "nimble/hci_common.h"
#include "ble_hs_test.h"
#include "ble_hs_test_util.h"
#include "ble_br_test_util.h"

#if MYNEWT_VAL(BLE_BREDR_L2CAP_ERTM)

#define BLE_BR_L2CAP_ERTM_TEST_PSM     0x1001
#define BLE_BR_L2CAP_ERTM_TEST_PSM_SRV 0x1005

/* How long a signaling request waits for its response. */
#define BLE_BR_L2CAP_ERTM_TEST_RTX_MS 30000

#define BLE_BR_L2CAP_ERTM_TEST_RR   BLE_BR_TEST_UTIL_ERTM_RR
#define BLE_BR_L2CAP_ERTM_TEST_REJ  BLE_BR_TEST_UTIL_ERTM_REJ
#define BLE_BR_L2CAP_ERTM_TEST_RNR  BLE_BR_TEST_UTIL_ERTM_RNR
#define BLE_BR_L2CAP_ERTM_TEST_SREJ BLE_BR_TEST_UTIL_ERTM_SREJ

#define BLE_BR_L2CAP_ERTM_TEST_SAR_NONE     BLE_BR_TEST_UTIL_ERTM_SAR_NONE
#define BLE_BR_L2CAP_ERTM_TEST_SAR_START    BLE_BR_TEST_UTIL_ERTM_SAR_START
#define BLE_BR_L2CAP_ERTM_TEST_SAR_END      BLE_BR_TEST_UTIL_ERTM_SAR_END
#define BLE_BR_L2CAP_ERTM_TEST_SAR_CONTINUE BLE_BR_TEST_UTIL_ERTM_SAR_CONTINUE

static const uint8_t ble_br_l2cap_ertm_test_addr[BLE_DEV_ADDR_LEN] = {
    0x01, 0x02, 0x03, 0x04, 0x05, 0x06,
};

/* A peer that takes four I-frames at a time, sent three times at most. */
static const struct ble_br_test_util_ertm_cfg ble_br_l2cap_ertm_test_cfg = {
    .tx_window = 4,
    .max_transmit = 3,
    .mps = 672,
    .info = 1,
};

static struct ble_br_l2cap_chan *ble_br_l2cap_ertm_test_chan;
static int ble_br_l2cap_ertm_test_connected_cnt;
static int ble_br_l2cap_ertm_test_connected_status;
static int ble_br_l2cap_ertm_test_disconnected_cnt;
static int ble_br_l2cap_ertm_test_rx_cnt;
static uint8_t ble_br_l2cap_ertm_test_rx_buf[MYNEWT_VAL(BLE_BREDR_L2CAP_MTU)];
static uint16_t ble_br_l2cap_ertm_test_rx_len;
/* What the owner does as it gets an SDU. */
static int ble_br_l2cap_ertm_test_rx_close;
static int ble_br_l2cap_ertm_test_rx_reply;
static int ble_br_l2cap_ertm_test_cb_arg;

static int
ble_br_l2cap_ertm_test_util_send(const void *data, uint16_t len)
{
    struct os_mbuf *om;
    int rc;

    om = ble_br_l2cap_alloc();
    TEST_ASSERT_FATAL(om != NULL);
    rc = os_mbuf_append(om, data, len);
    TEST_ASSERT_FATAL(rc == 0);

    return ble_br_l2cap_send(ble_br_l2cap_ertm_test_chan, om);
}

static void
ble_br_l2cap_ertm_test_connected(struct ble_br_l2cap_chan *chan, int status, void *arg)
{
    TEST_ASSERT(arg == &ble_br_l2cap_ertm_test_cb_arg);

    ble_br_l2cap_ertm_test_chan = chan;
    ble_br_l2cap_ertm_test_connected_cnt++;
    ble_br_l2cap_ertm_test_connected_status = status;
}

static void
ble_br_l2cap_ertm_test_disconnected(struct ble_br_l2cap_chan *chan, void *arg)
{
    TEST_ASSERT(arg == &ble_br_l2cap_ertm_test_cb_arg);
    TEST_ASSERT(chan == ble_br_l2cap_ertm_test_chan);

    ble_br_l2cap_ertm_test_disconnected_cnt++;
}

static void
ble_br_l2cap_ertm_test_recv(struct ble_br_l2cap_chan *chan, struct os_mbuf *om,
                            void *arg)
{
    int rc;

    TEST_ASSERT(arg == &ble_br_l2cap_ertm_test_cb_arg);
    TEST_ASSERT(chan == ble_br_l2cap_ertm_test_chan);
    TEST_ASSERT_FATAL(OS_MBUF_PKTLEN(om) <= sizeof ble_br_l2cap_ertm_test_rx_buf);

    ble_br_l2cap_ertm_test_rx_len = OS_MBUF_PKTLEN(om);
    rc = os_mbuf_copydata(om, 0, ble_br_l2cap_ertm_test_rx_len,
                          ble_br_l2cap_ertm_test_rx_buf);
    TEST_ASSERT_FATAL(rc == 0);

    ble_br_l2cap_ertm_test_rx_cnt++;

    if (ble_br_l2cap_ertm_test_rx_reply) {
        rc = ble_br_l2cap_ertm_test_util_send("reply", 5);
        TEST_ASSERT(rc == 0);
    }
    if (ble_br_l2cap_ertm_test_rx_close) {
        rc = ble_br_l2cap_disconnect(chan);
        TEST_ASSERT(rc == 0);
    }
}

static const struct ble_br_l2cap_chan_ops ble_br_l2cap_ertm_test_ops = {
    .connected = ble_br_l2cap_ertm_test_connected,
    .disconnected = ble_br_l2cap_ertm_test_disconnected,
    .recv = ble_br_l2cap_ertm_test_recv,
};

static int
ble_br_l2cap_ertm_test_accept(uint16_t conn_handle,
                              const struct ble_br_l2cap_chan_ops **ops, void **arg)
{
    TEST_ASSERT(conn_handle == 2);

    *ops = &ble_br_l2cap_ertm_test_ops;
    *arg = &ble_br_l2cap_ertm_test_cb_arg;

    return 0;
}

static struct ble_br_l2cap_server ble_br_l2cap_ertm_test_server = {
    .psm = BLE_BR_L2CAP_ERTM_TEST_PSM_SRV,
    .mode = BLE_BR_L2CAP_MODE_ERTM,
    .accept = ble_br_l2cap_ertm_test_accept,
};

static void
ble_br_l2cap_ertm_test_util_init(void)
{
    int rc;

    ble_br_test_util_init();

    ble_br_l2cap_ertm_test_chan = NULL;
    ble_br_l2cap_ertm_test_connected_cnt = 0;
    ble_br_l2cap_ertm_test_connected_status = -1;
    ble_br_l2cap_ertm_test_disconnected_cnt = 0;
    ble_br_l2cap_ertm_test_rx_cnt = 0;
    ble_br_l2cap_ertm_test_rx_len = 0;
    ble_br_l2cap_ertm_test_rx_close = 0;
    ble_br_l2cap_ertm_test_rx_reply = 0;

    rc = ble_br_l2cap_server_register(&ble_br_l2cap_ertm_test_server);
    TEST_ASSERT_FATAL(rc == 0);

    ble_br_test_util_create_conn(2, ble_br_l2cap_ertm_test_addr, 0);
}

/**
 * Has the host ask for a channel, which the peer accepts up to its
 * configuration.
 */
static void
ble_br_l2cap_ertm_test_util_connect(struct ble_br_test_util_chan *chan,
                                    uint8_t mode, uint16_t peer_cid)
{
    int rc;

    rc = ble_br_l2cap_connect(
        2, BLE_BR_L2CAP_ERTM_TEST_PSM, mode, &ble_br_l2cap_ertm_test_ops,
        &ble_br_l2cap_ertm_test_cb_arg, &ble_br_l2cap_ertm_test_chan);
    TEST_ASSERT_FATAL(rc == 0);

    ble_br_test_util_l2cap_rx_conn_rsp(chan, 2, BLE_BR_L2CAP_ERTM_TEST_PSM, peer_cid);
}

/**
 * Starts the host and opens a channel in enhanced retransmission mode to a
 * peer that asks for the given configuration.
 */
static void
ble_br_l2cap_ertm_test_util_open_cfg(struct ble_br_test_util_ertm *ertm,
                                     const struct ble_br_test_util_ertm_cfg *cfg,
                                     uint8_t mode)
{
    struct ble_br_test_util_chan chan;

    ble_br_l2cap_ertm_test_util_init();

    ble_br_l2cap_ertm_test_util_connect(&chan, mode, 0x0050);
    ble_br_test_util_ertm_config(ertm, &chan, cfg,
                                 (mode & BLE_BR_L2CAP_MODE_F_NO_FCS) != 0);

    TEST_ASSERT(ble_br_l2cap_ertm_test_connected_cnt == 1);
    TEST_ASSERT(ble_br_l2cap_ertm_test_connected_status == 0);
    TEST_ASSERT(ble_br_l2cap_chan_mode(ble_br_l2cap_ertm_test_chan) ==
                BLE_BR_L2CAP_MODE_ERTM);
    ble_br_test_util_verify_tx_none();
}

static void
ble_br_l2cap_ertm_test_util_open(struct ble_br_test_util_ertm *ertm)
{
    ble_br_l2cap_ertm_test_util_open_cfg(ertm, &ble_br_l2cap_ertm_test_cfg,
                                         BLE_BR_L2CAP_MODE_ERTM_MANDATORY);
}

/**
 * Has the host close the channel, and ensures nothing is left of it.
 */
static void
ble_br_l2cap_ertm_test_util_close(const struct ble_br_test_util_ertm *ertm)
{
    int rc;

    rc = ble_br_l2cap_disconnect(ble_br_l2cap_ertm_test_chan);
    TEST_ASSERT(rc == 0);
    ble_br_test_util_l2cap_verify_tx_disconnect(&ertm->chan);
    TEST_ASSERT(ble_br_l2cap_ertm_test_disconnected_cnt == 0);

    /* No timer is left. */
    TEST_ASSERT(ble_br_test_util_time_advance(0) == BLE_HS_FOREVER);

    ble_br_test_util_verify_tx_none();
    ble_hs_test_util_assert_mbufs_freed(NULL);
}

/**
 * Verifies the host gave up on the channel and told its owner.
 */
static void
ble_br_l2cap_ertm_test_util_verify_dropped(const struct ble_br_test_util_ertm *ertm)
{
    ble_br_test_util_l2cap_verify_tx_disconnect(&ertm->chan);
    TEST_ASSERT(ble_br_l2cap_ertm_test_disconnected_cnt == 1);

    /* Frames for the channel that is gone are dropped. */
    ble_br_test_util_ertm_rx_sframe(ertm, BLE_BR_L2CAP_ERTM_TEST_RR, 0, 1, 0);
    TEST_ASSERT(ble_br_test_util_time_advance(0) == BLE_HS_FOREVER);

    ble_br_test_util_verify_tx_none();
    ble_hs_test_util_assert_mbufs_freed(NULL);
}

static void
ble_br_l2cap_ertm_test_util_verify_rx(int cnt, const void *data, uint16_t len)
{
    TEST_ASSERT(ble_br_l2cap_ertm_test_rx_cnt == cnt);
    TEST_ASSERT_FATAL(ble_br_l2cap_ertm_test_rx_len == len);
    TEST_ASSERT(memcmp(ble_br_l2cap_ertm_test_rx_buf, data, len) == 0);
}

static void
ble_br_l2cap_ertm_test_util_verify_tx_iframe(const struct ble_br_test_util_ertm *ertm,
                                             uint8_t tx_seq, uint8_t req_seq,
                                             int f, const void *data, uint16_t len)
{
    const uint8_t *payload;
    uint16_t payload_len;

    payload = ble_br_test_util_ertm_verify_tx_iframe(
        ertm, tx_seq, req_seq, BLE_BR_L2CAP_ERTM_TEST_SAR_NONE, f, &payload_len);
    TEST_ASSERT_FATAL(payload_len == len);
    TEST_ASSERT(memcmp(payload, data, len) == 0);
}

static int32_t
ble_br_l2cap_ertm_test_util_time_advance_ms(uint32_t ms)
{
    return ble_br_test_util_time_advance(ble_npl_time_ms_to_ticks32(ms));
}

/**
 * Lets time pass up to a tick before a timeout, and ensures nothing is sent
 * meanwhile; then lets that tick pass.
 */
static void
ble_br_l2cap_ertm_test_util_time_expire_ms(uint32_t ms)
{
    ble_br_test_util_time_advance(ble_npl_time_ms_to_ticks32(ms) - 1);
    ble_br_test_util_verify_tx_none();
    ble_br_test_util_time_advance(1);
}

TEST_CASE_SELF(ble_br_l2cap_ertm_test_fcs)
{
    /* The frames the specification gives as examples of the FCS. */
    static const uint8_t iframe[] = {
        0x02, 0x00, 0x00, 0x01, 0x02, 0x03, 0x04,
        0x05, 0x06, 0x07, 0x08, 0x09, 0x38, 0x61,
    };
    static const uint8_t rr[] = { 0x01, 0x01, 0xd4, 0x14 };
    struct ble_br_test_util_chan chan;
    struct ble_br_test_util_ertm ertm;
    uint8_t buf[sizeof iframe];
    int rc;

    ble_br_l2cap_ertm_test_util_init();

    /* The examples are for channel 0x0040, in both directions here. */
    ble_br_l2cap_ertm_test_util_connect(&chan, BLE_BR_L2CAP_MODE_ERTM, 0x0040);
    TEST_ASSERT_FATAL(chan.our_cid == 0x0040);
    ble_br_test_util_ertm_config(&ertm, &chan, &ble_br_l2cap_ertm_test_cfg, 0);
    TEST_ASSERT(ble_br_l2cap_ertm_test_connected_cnt == 1);

    /*** The second I-frame of the host is the one of the example. */
    rc = ble_br_l2cap_ertm_test_util_send("a", 1);
    TEST_ASSERT(rc == 0);
    ble_br_l2cap_ertm_test_util_verify_tx_iframe(&ertm, 0, 0, 0, "a", 1);

    rc = ble_br_l2cap_ertm_test_util_send(iframe + 2, 10);
    TEST_ASSERT(rc == 0);
    ble_br_test_util_verify_tx_l2cap(2, 0x0040, iframe, sizeof iframe);

    /*** So is the acknowledgement of the first I-frame of the peer. */
    ble_br_test_util_ertm_rx_iframe(&ertm, 0, 0,
                                    BLE_BR_L2CAP_ERTM_TEST_SAR_NONE, 0, "b", 1);
    ble_br_l2cap_ertm_test_util_verify_rx(1, "b", 1);
    ble_br_test_util_verify_tx_l2cap(2, 0x0040, rr, sizeof rr);

    /*** The I-frame of the example is taken as the second one of the peer. */
    memcpy(buf, iframe, sizeof buf);
    buf[sizeof buf - 1] ^= 0x01;
    ble_br_test_util_rx_l2cap(2, 0x0040, buf, sizeof buf);
    TEST_ASSERT(ble_br_l2cap_ertm_test_rx_cnt == 1);
    ble_br_test_util_verify_tx_none();

    ble_br_test_util_rx_l2cap(2, 0x0040, iframe, sizeof iframe);
    ble_br_l2cap_ertm_test_util_verify_rx(2, iframe + 2, 10);
    ble_br_test_util_ertm_verify_tx_sframe(&ertm, BLE_BR_L2CAP_ERTM_TEST_RR, 2, 0, 0);

    ble_br_test_util_ertm_rx_sframe(&ertm, BLE_BR_L2CAP_ERTM_TEST_RR, 2, 0, 0);
    ble_br_l2cap_ertm_test_util_close(&ertm);
}

TEST_CASE_SELF(ble_br_l2cap_ertm_test_config)
{
    struct ble_br_test_util_ertm_cfg cfg = ble_br_l2cap_ertm_test_cfg;
    struct ble_br_test_util_chan chan;
    struct ble_br_test_util_ertm ertm;
    uint16_t len;
    int rc;

    /*** The host asks the peer for its features, then for the mode. */
    ble_br_l2cap_ertm_test_util_open_cfg(&ertm, &cfg, BLE_BR_L2CAP_MODE_ERTM);
    TEST_ASSERT(ble_br_l2cap_chan_peer_mtu(ble_br_l2cap_ertm_test_chan) == 672);

    /* Data goes both ways. */
    rc = ble_br_l2cap_ertm_test_util_send("abc", 3);
    TEST_ASSERT(rc == 0);
    TEST_ASSERT(memcmp(ble_br_test_util_ertm_verify_tx_sdu(&ertm, &len), "abc", 3) == 0);
    TEST_ASSERT(len == 3);

    ble_br_test_util_ertm_rx_sdu(&ertm, "wxyz", 4);
    ble_br_l2cap_ertm_test_util_verify_rx(1, "wxyz", 4);
    ble_br_test_util_ertm_verify_tx_sframe(&ertm, BLE_BR_L2CAP_ERTM_TEST_RR, 1, 0, 0);

    ble_br_l2cap_ertm_test_util_close(&ertm);

    /*** The features are known for the next channel of the connection. */
    cfg.info = 0;
    ble_br_l2cap_ertm_test_util_connect(&chan, BLE_BR_L2CAP_MODE_ERTM_MANDATORY, 0x0051);
    ble_br_test_util_ertm_config(&ertm, &chan, &cfg, 0);
    TEST_ASSERT(ble_br_l2cap_ertm_test_connected_cnt == 2);
    TEST_ASSERT(ble_br_l2cap_ertm_test_connected_status == 0);

    ble_br_l2cap_ertm_test_util_close(&ertm);
}

TEST_CASE_SELF(ble_br_l2cap_ertm_test_config_incoming)
{
    static const uint8_t rfc_no_window[] = {
        0x04, 0x09, 0x03, 0x00, 0x03, 0x00, 0x00, 0x00, 0x00, 0xa0, 0x02,
    };
    static const uint8_t rfc_no_mps[] = {
        0x04, 0x09, 0x03, 0x04, 0x03, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00,
    };
    static const uint8_t rfc_streaming[] = {
        0x04, 0x09, 0x04, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0xa0, 0x02,
    };
    struct ble_br_test_util_ertm_cfg cfg = {
        /* More than the host sends. */
        .tx_window = 63,
        .max_transmit = 0,
        .mps = 1000,
    };
    struct ble_br_test_util_chan chan;
    struct ble_br_test_util_ertm ertm;
    const uint8_t *cmd;
    uint8_t buf[4 + 11];
    uint8_t info_ident;
    uint8_t ident;
    uint16_t len;
    int rc;

    ble_br_l2cap_ertm_test_util_init();

    /*** The peer opens a channel to a server that prefers the mode. */
    put_le16(buf + 0, BLE_BR_L2CAP_ERTM_TEST_PSM_SRV);
    put_le16(buf + 2, 0x0050);
    ble_br_test_util_rx_sig(2, BLE_BR_TEST_UTIL_SIG_CONN_REQ,
                            ble_br_test_util_next_ident(), buf, 4);

    cmd = ble_br_test_util_verify_tx_sig(2, BLE_BR_TEST_UTIL_SIG_CONN_RSP, NULL, 8);
    TEST_ASSERT(get_le16(cmd + 4) == 0);
    chan.conn_handle = 2;
    chan.our_cid = get_le16(cmd + 0);
    chan.peer_cid = 0x0050;

    /* The host asks for the features of the peer before anything else. */
    cmd = ble_br_test_util_verify_tx_sig(2, BLE_BR_TEST_UTIL_SIG_INFO_REQ,
                                         &info_ident, 2);
    TEST_ASSERT(get_le16(cmd) == 0x0002);
    ble_br_test_util_verify_tx_none();

    /*** Requests of the peer the host cannot take. */

    /* No window or no payload to send in. */
    put_le16(buf + 0, chan.our_cid);
    put_le16(buf + 2, 0);
    memcpy(buf + 4, rfc_no_window, sizeof rfc_no_window);
    ident = ble_br_test_util_next_ident();
    ble_br_test_util_rx_sig(2, BLE_BR_TEST_UTIL_SIG_CONFIG_REQ, ident, buf, sizeof buf);
    cmd = ble_br_test_util_verify_tx_sig(2, BLE_BR_TEST_UTIL_SIG_CONFIG_RSP, NULL, 6);
    TEST_ASSERT(get_le16(cmd + 4) == 2);

    memcpy(buf + 4, rfc_no_mps, sizeof rfc_no_mps);
    ident = ble_br_test_util_next_ident();
    ble_br_test_util_rx_sig(2, BLE_BR_TEST_UTIL_SIG_CONFIG_REQ, ident, buf, sizeof buf);
    cmd = ble_br_test_util_verify_tx_sig(2, BLE_BR_TEST_UTIL_SIG_CONFIG_RSP, NULL, 6);
    TEST_ASSERT(get_le16(cmd + 4) == 2);

    /* Another mode: the one of the host is proposed, with what it takes. */
    memcpy(buf + 4, rfc_streaming, sizeof rfc_streaming);
    ident = ble_br_test_util_next_ident();
    ble_br_test_util_rx_sig(2, BLE_BR_TEST_UTIL_SIG_CONFIG_REQ, ident, buf, sizeof buf);
    cmd = ble_br_test_util_verify_tx_sig(2, BLE_BR_TEST_UTIL_SIG_CONFIG_RSP,
                                         NULL, 6 + 11);
    TEST_ASSERT(get_le16(cmd + 4) == 1);
    TEST_ASSERT(cmd[6] == 0x04);
    TEST_ASSERT(cmd[7] == 9);
    TEST_ASSERT(cmd[8] == 0x03);
    TEST_ASSERT(cmd[9] == MYNEWT_VAL(BLE_BREDR_L2CAP_ERTM_RX_WINDOW));
    TEST_ASSERT(cmd[10] == MYNEWT_VAL(BLE_BREDR_L2CAP_ERTM_MAX_TRANSMIT));
    TEST_ASSERT(get_le16(cmd + 15) == MYNEWT_VAL(BLE_BREDR_L2CAP_ERTM_MPS));

    TEST_ASSERT(ble_br_l2cap_ertm_test_connected_cnt == 0);

    /*** The peer tells its features; both sides agree on the mode. */
    put_le16(buf + 0, 0x0002);
    put_le16(buf + 2, 0);
    put_le32(buf + 4, BLE_BR_TEST_UTIL_FEAT_ERTM);
    ble_br_test_util_rx_sig(2, BLE_BR_TEST_UTIL_SIG_INFO_RSP, info_ident, buf, 8);

    ble_br_test_util_ertm_config(&ertm, &chan, &cfg, 0);
    TEST_ASSERT(ble_br_l2cap_ertm_test_connected_cnt == 1);
    TEST_ASSERT(ble_br_l2cap_ertm_test_connected_status == 0);
    TEST_ASSERT(ble_br_l2cap_chan_mode(ble_br_l2cap_ertm_test_chan) ==
                BLE_BR_L2CAP_MODE_ERTM);

    rc = ble_br_l2cap_ertm_test_util_send("abc", 3);
    TEST_ASSERT(rc == 0);
    ble_br_test_util_ertm_verify_tx_sdu(&ertm, &len);
    TEST_ASSERT(len == 3);

    ble_br_l2cap_ertm_test_util_close(&ertm);
}

/**
 * Verifies the request of the host for basic mode, on a channel it wanted
 * in another one, and has the peer accept it.
 */
static void
ble_br_l2cap_ertm_test_util_config_basic_req(const struct ble_br_test_util_chan *chan)
{
    static const uint8_t rfc_basic[] = {
        0x04, 0x09, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00,
    };
    const uint8_t *cmd;
    uint8_t buf[6];
    uint8_t ident;

    cmd = ble_br_test_util_verify_tx_sig(2, BLE_BR_TEST_UTIL_SIG_CONFIG_REQ,
                                         &ident, 4 + 4 + 11);
    TEST_ASSERT(get_le16(cmd + 0) == chan->peer_cid);
    TEST_ASSERT(cmd[4] == 0x01);
    TEST_ASSERT(memcmp(cmd + 8, rfc_basic, sizeof rfc_basic) == 0);

    put_le16(buf + 0, chan->our_cid);
    put_le16(buf + 2, 0);
    put_le16(buf + 4, 0);
    ble_br_test_util_rx_sig(2, BLE_BR_TEST_UTIL_SIG_CONFIG_RSP, ident, buf, sizeof buf);
}

/**
 * Has the peer ask for basic mode, which the host accepts.
 */
static void
ble_br_l2cap_ertm_test_util_config_basic_rsp(const struct ble_br_test_util_chan *chan)
{
    const uint8_t *cmd;
    uint8_t buf[4];
    uint8_t ident;

    put_le16(buf + 0, chan->our_cid);
    put_le16(buf + 2, 0);
    ble_br_test_util_rx_sig(2, BLE_BR_TEST_UTIL_SIG_CONFIG_REQ,
                            ble_br_test_util_next_ident(), buf, sizeof buf);

    cmd = ble_br_test_util_verify_tx_sig(2, BLE_BR_TEST_UTIL_SIG_CONFIG_RSP,
                                         &ident, 6);
    TEST_ASSERT(get_le16(cmd + 0) == chan->peer_cid);
    TEST_ASSERT(get_le16(cmd + 4) == 0);
}

/**
 * Verifies the channel is open in basic mode: SDUs go as they are.
 */
static void
ble_br_l2cap_ertm_test_util_verify_basic(const struct ble_br_test_util_chan *chan,
                                         int connected_cnt)
{
    int rx_cnt = ble_br_l2cap_ertm_test_rx_cnt;
    int rc;

    TEST_ASSERT(ble_br_l2cap_ertm_test_connected_cnt == connected_cnt);
    TEST_ASSERT(ble_br_l2cap_ertm_test_connected_status == 0);
    TEST_ASSERT(ble_br_l2cap_chan_mode(ble_br_l2cap_ertm_test_chan) ==
                BLE_BR_L2CAP_MODE_BASIC);

    rc = ble_br_l2cap_ertm_test_util_send("abc", 3);
    TEST_ASSERT(rc == 0);
    ble_br_test_util_verify_tx_l2cap(2, chan->peer_cid, "abc", 3);

    ble_br_test_util_rx_l2cap(2, chan->our_cid, "wxyz", 4);
    ble_br_l2cap_ertm_test_util_verify_rx(rx_cnt + 1, "wxyz", 4);

    rc = ble_br_l2cap_disconnect(ble_br_l2cap_ertm_test_chan);
    TEST_ASSERT(rc == 0);
    ble_br_test_util_l2cap_verify_tx_disconnect(chan);

    ble_br_test_util_verify_tx_none();
    ble_hs_test_util_assert_mbufs_freed(NULL);
}

TEST_CASE_SELF(ble_br_l2cap_ertm_test_config_fallback)
{
    static const uint8_t rfc_basic[] = {
        0x04, 0x09, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00,
    };
    struct ble_br_test_util_chan chan;
    uint8_t buf[6 + sizeof rfc_basic];
    uint8_t ident;

    ble_br_l2cap_ertm_test_util_init();

    /*** The peer does the mode but answers that it wants basic mode. */
    ble_br_l2cap_ertm_test_util_connect(&chan, BLE_BR_L2CAP_MODE_ERTM, 0x0050);
    ble_br_test_util_l2cap_rx_info_rsp(2, BLE_BR_TEST_UTIL_FEAT_ERTM);
    ble_br_test_util_verify_tx_sig(2, BLE_BR_TEST_UTIL_SIG_CONFIG_REQ, &ident,
                                   4 + 4 + 11);

    put_le16(buf + 0, chan.our_cid);
    put_le16(buf + 2, 0);
    put_le16(buf + 4, 1);
    memcpy(buf + 6, rfc_basic, sizeof rfc_basic);
    ble_br_test_util_rx_sig(2, BLE_BR_TEST_UTIL_SIG_CONFIG_RSP, ident, buf, sizeof buf);

    /* The host asks again, for basic mode. */
    ble_br_l2cap_ertm_test_util_config_basic_req(&chan);
    TEST_ASSERT(ble_br_l2cap_ertm_test_connected_cnt == 0);

    ble_br_l2cap_ertm_test_util_config_basic_rsp(&chan);
    ble_br_l2cap_ertm_test_util_verify_basic(&chan, 1);

    /*** The peer asks for basic mode before it answers the host. */
    ble_br_l2cap_ertm_test_util_connect(&chan, BLE_BR_L2CAP_MODE_ERTM, 0x0051);
    ble_br_test_util_verify_tx_sig(2, BLE_BR_TEST_UTIL_SIG_CONFIG_REQ, &ident,
                                   4 + 4 + 11);

    ble_br_l2cap_ertm_test_util_config_basic_rsp(&chan);
    TEST_ASSERT(ble_br_l2cap_ertm_test_connected_cnt == 1);

    /* The answer to the first request of the host is of no use anymore. */
    put_le16(buf + 0, chan.our_cid);
    put_le16(buf + 2, 0);
    put_le16(buf + 4, 0);
    ble_br_test_util_rx_sig(2, BLE_BR_TEST_UTIL_SIG_CONFIG_RSP, ident, buf, 6);
    TEST_ASSERT(ble_br_l2cap_ertm_test_connected_cnt == 1);

    ble_br_l2cap_ertm_test_util_config_basic_req(&chan);
    ble_br_l2cap_ertm_test_util_verify_basic(&chan, 2);

    /*** The peer asks for basic mode while the host waits for its features. */
    ble_br_l2cap_ertm_test_util_init();
    ble_br_l2cap_ertm_test_util_connect(&chan, BLE_BR_L2CAP_MODE_ERTM, 0x0050);
    ble_br_test_util_verify_tx_sig(2, BLE_BR_TEST_UTIL_SIG_INFO_REQ, &ident, 2);

    ble_br_l2cap_ertm_test_util_config_basic_rsp(&chan);
    ble_br_l2cap_ertm_test_util_config_basic_req(&chan);
    ble_br_l2cap_ertm_test_util_verify_basic(&chan, 1);

    /* The features that come late change nothing. */
    put_le16(buf + 0, 0x0002);
    put_le16(buf + 2, 0);
    put_le32(buf + 4, BLE_BR_TEST_UTIL_FEAT_ERTM);
    ble_br_test_util_rx_sig(2, BLE_BR_TEST_UTIL_SIG_INFO_RSP, ident, buf, 8);
    ble_br_test_util_verify_tx_none();
}

TEST_CASE_SELF(ble_br_l2cap_ertm_test_config_no_feature)
{
    struct ble_br_test_util_chan chan;
    uint8_t buf[4];
    uint8_t ident;
    int rc;

    /*** A peer with basic mode only: the channel is in basic mode. */
    ble_br_l2cap_ertm_test_util_init();
    ble_br_l2cap_ertm_test_util_connect(&chan, BLE_BR_L2CAP_MODE_ERTM, 0x0050);
    ble_br_test_util_l2cap_rx_info_rsp(2, 0x00000080);
    ble_br_test_util_l2cap_config(&chan);
    ble_br_l2cap_ertm_test_util_verify_basic(&chan, 1);

    /* Unless the owner has no use for that mode. */
    rc = ble_br_l2cap_connect(
        2, BLE_BR_L2CAP_ERTM_TEST_PSM, BLE_BR_L2CAP_MODE_ERTM_MANDATORY,
        &ble_br_l2cap_ertm_test_ops, &ble_br_l2cap_ertm_test_cb_arg,
        &ble_br_l2cap_ertm_test_chan);
    TEST_ASSERT_FATAL(rc == 0);
    ble_br_test_util_l2cap_rx_conn_rsp(&chan, 2, BLE_BR_L2CAP_ERTM_TEST_PSM, 0x0051);

    ble_br_test_util_l2cap_verify_tx_disconnect(&chan);
    TEST_ASSERT(ble_br_l2cap_ertm_test_connected_cnt == 2);
    TEST_ASSERT(ble_br_l2cap_ertm_test_connected_status == BLE_HS_ENOTSUP);
    TEST_ASSERT(ble_br_l2cap_ertm_test_disconnected_cnt == 0);

    /*** A peer that does not know the request has no features. */
    ble_br_l2cap_ertm_test_util_init();
    ble_br_l2cap_ertm_test_util_connect(&chan, BLE_BR_L2CAP_MODE_ERTM, 0x0050);
    ble_br_test_util_verify_tx_sig(2, BLE_BR_TEST_UTIL_SIG_INFO_REQ, &ident, 2);

    put_le16(buf, 0x0000);
    ble_br_test_util_rx_sig(2, BLE_BR_TEST_UTIL_SIG_CMD_REJECT, ident, buf, 2);
    ble_br_test_util_l2cap_config(&chan);
    ble_br_l2cap_ertm_test_util_verify_basic(&chan, 1);

    /*** Nor has one that tells it has none to tell. */
    ble_br_l2cap_ertm_test_util_init();
    ble_br_l2cap_ertm_test_util_connect(&chan, BLE_BR_L2CAP_MODE_ERTM, 0x0050);
    ble_br_test_util_verify_tx_sig(2, BLE_BR_TEST_UTIL_SIG_INFO_REQ, &ident, 2);

    put_le16(buf + 0, 0x0002);
    put_le16(buf + 2, 0x0001);
    ble_br_test_util_rx_sig(2, BLE_BR_TEST_UTIL_SIG_INFO_RSP, ident, buf, 4);
    ble_br_test_util_l2cap_config(&chan);
    ble_br_l2cap_ertm_test_util_verify_basic(&chan, 1);

    /*** Nor one that does not answer in time. */
    ble_br_l2cap_ertm_test_util_init();
    ble_br_l2cap_ertm_test_util_connect(&chan, BLE_BR_L2CAP_MODE_ERTM_MANDATORY, 0x0050);
    ble_br_test_util_verify_tx_sig(2, BLE_BR_TEST_UTIL_SIG_INFO_REQ, &ident, 2);

    ble_br_l2cap_ertm_test_util_time_expire_ms(BLE_BR_L2CAP_ERTM_TEST_RTX_MS);
    ble_br_test_util_l2cap_verify_tx_disconnect(&chan);
    TEST_ASSERT(ble_br_l2cap_ertm_test_connected_cnt == 1);
    TEST_ASSERT(ble_br_l2cap_ertm_test_connected_status == BLE_HS_ENOTSUP);

    ble_br_test_util_verify_tx_none();
    ble_hs_test_util_assert_mbufs_freed(NULL);
}

TEST_CASE_SELF(ble_br_l2cap_ertm_test_config_mandatory)
{
    static const uint8_t rfc_basic[] = {
        0x04, 0x09, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00,
    };
    static const uint8_t rfc_ertm[] = {
        0x04, 0x09, 0x03, 0x04, 0x03, 0x00, 0x00, 0x00, 0x00, 0xa0, 0x02,
    };
    struct ble_br_test_util_ertm_cfg cfg = ble_br_l2cap_ertm_test_cfg;
    struct ble_br_test_util_chan chan;
    struct ble_br_test_util_ertm ertm;
    uint8_t buf[6 + sizeof rfc_basic];
    uint8_t ident;
    int rc;

    ble_br_l2cap_ertm_test_util_init();

    /*** The peer answers that it wants basic mode: the channel is closed. */
    ble_br_l2cap_ertm_test_util_connect(&chan, BLE_BR_L2CAP_MODE_ERTM_MANDATORY, 0x0050);
    ble_br_test_util_l2cap_rx_info_rsp(2, BLE_BR_TEST_UTIL_FEAT_ERTM);
    ble_br_test_util_verify_tx_sig(2, BLE_BR_TEST_UTIL_SIG_CONFIG_REQ, &ident,
                                   4 + 4 + 11);

    put_le16(buf + 0, chan.our_cid);
    put_le16(buf + 2, 0);
    put_le16(buf + 4, 1);
    memcpy(buf + 6, rfc_basic, sizeof rfc_basic);
    ble_br_test_util_rx_sig(2, BLE_BR_TEST_UTIL_SIG_CONFIG_RSP, ident, buf, sizeof buf);

    ble_br_test_util_l2cap_verify_tx_disconnect(&chan);
    TEST_ASSERT(ble_br_l2cap_ertm_test_connected_cnt == 1);
    TEST_ASSERT(ble_br_l2cap_ertm_test_connected_status == BLE_HS_ENOTSUP);

    /*** The peer asks for basic mode: the channel is closed. */
    ble_br_l2cap_ertm_test_util_connect(&chan, BLE_BR_L2CAP_MODE_ERTM_MANDATORY, 0x0051);
    ble_br_test_util_verify_tx_sig(2, BLE_BR_TEST_UTIL_SIG_CONFIG_REQ, &ident,
                                   4 + 4 + 11);

    put_le16(buf + 0, chan.our_cid);
    put_le16(buf + 2, 0);
    ble_br_test_util_rx_sig(2, BLE_BR_TEST_UTIL_SIG_CONFIG_REQ,
                            ble_br_test_util_next_ident(), buf, 4);

    ble_br_test_util_l2cap_verify_tx_disconnect(&chan);
    TEST_ASSERT(ble_br_l2cap_ertm_test_connected_cnt == 2);
    TEST_ASSERT(ble_br_l2cap_ertm_test_connected_status == BLE_HS_ENOTSUP);

    /*** The peer agrees, to another mode: the channel is closed. */
    ble_br_l2cap_ertm_test_util_connect(&chan, BLE_BR_L2CAP_MODE_ERTM_MANDATORY, 0x0052);
    ble_br_test_util_verify_tx_sig(2, BLE_BR_TEST_UTIL_SIG_CONFIG_REQ, &ident,
                                   4 + 4 + 11);

    put_le16(buf + 0, chan.our_cid);
    put_le16(buf + 2, 0);
    put_le16(buf + 4, 0);
    memcpy(buf + 6, rfc_basic, sizeof rfc_basic);
    ble_br_test_util_rx_sig(2, BLE_BR_TEST_UTIL_SIG_CONFIG_RSP, ident, buf, sizeof buf);

    ble_br_test_util_l2cap_verify_tx_disconnect(&chan);
    TEST_ASSERT(ble_br_l2cap_ertm_test_connected_cnt == 3);
    TEST_ASSERT(ble_br_l2cap_ertm_test_connected_status == BLE_HS_EREJECT);

    /*** The peer refuses what the host takes: the channel is closed. */
    ble_br_l2cap_ertm_test_util_connect(&chan, BLE_BR_L2CAP_MODE_ERTM_MANDATORY, 0x0053);
    ble_br_test_util_verify_tx_sig(2, BLE_BR_TEST_UTIL_SIG_CONFIG_REQ, &ident,
                                   4 + 4 + 11);

    put_le16(buf + 0, chan.our_cid);
    put_le16(buf + 2, 0);
    put_le16(buf + 4, 1);
    memcpy(buf + 6, rfc_ertm, sizeof rfc_ertm);
    ble_br_test_util_rx_sig(2, BLE_BR_TEST_UTIL_SIG_CONFIG_RSP, ident, buf, sizeof buf);

    ble_br_test_util_l2cap_verify_tx_disconnect(&chan);
    TEST_ASSERT(ble_br_l2cap_ertm_test_connected_cnt == 4);
    TEST_ASSERT(ble_br_l2cap_ertm_test_connected_status == BLE_HS_EREJECT);
    TEST_ASSERT(ble_br_l2cap_ertm_test_disconnected_cnt == 0);

    /*** There is one channel in the mode at a time. */
    cfg.info = 0;
    ble_br_l2cap_ertm_test_util_connect(&chan, BLE_BR_L2CAP_MODE_ERTM_MANDATORY, 0x0054);
    ble_br_test_util_ertm_config(&ertm, &chan, &cfg, 0);
    TEST_ASSERT(ble_br_l2cap_ertm_test_connected_cnt == 5);
    TEST_ASSERT(ble_br_l2cap_ertm_test_connected_status == 0);

    rc = ble_br_l2cap_connect(
        2, BLE_BR_L2CAP_ERTM_TEST_PSM, BLE_BR_L2CAP_MODE_ERTM_MANDATORY,
        &ble_br_l2cap_ertm_test_ops, &ble_br_l2cap_ertm_test_cb_arg, NULL);
    TEST_ASSERT(rc == BLE_HS_ENOMEM);

    ble_br_l2cap_ertm_test_util_close(&ertm);
}

TEST_CASE_SELF(ble_br_l2cap_ertm_test_config_fcs)
{
    struct ble_br_test_util_ertm_cfg cfg = ble_br_l2cap_ertm_test_cfg;
    struct ble_br_test_util_chan chan;
    struct ble_br_test_util_ertm ertm;
    uint16_t len;
    int rc;

    /*** Both sides propose frames with no FCS: there is none. */
    cfg.no_fcs = 1;
    ble_br_l2cap_ertm_test_util_open_cfg(
        &ertm, &cfg, BLE_BR_L2CAP_MODE_ERTM | BLE_BR_L2CAP_MODE_F_NO_FCS);
    TEST_ASSERT(!ertm.fcs);

    rc = ble_br_l2cap_ertm_test_util_send("abc", 3);
    TEST_ASSERT(rc == 0);
    ble_br_test_util_ertm_verify_tx_sdu(&ertm, &len);
    TEST_ASSERT(len == 3);

    ble_br_test_util_ertm_rx_sdu(&ertm, "wxyz", 4);
    ble_br_l2cap_ertm_test_util_verify_rx(1, "wxyz", 4);
    ble_br_test_util_ertm_verify_tx_sframe(&ertm, BLE_BR_L2CAP_ERTM_TEST_RR, 1, 0, 0);

    ble_br_l2cap_ertm_test_util_close(&ertm);

    /*** Only the host does: there is one. */
    cfg.no_fcs = 0;
    ble_br_l2cap_ertm_test_util_open_cfg(
        &ertm, &cfg, BLE_BR_L2CAP_MODE_ERTM | BLE_BR_L2CAP_MODE_F_NO_FCS);
    TEST_ASSERT(ertm.fcs);

    rc = ble_br_l2cap_ertm_test_util_send("abc", 3);
    TEST_ASSERT(rc == 0);
    ble_br_test_util_ertm_verify_tx_sdu(&ertm, &len);
    TEST_ASSERT(len == 3);

    ble_br_test_util_ertm_rx_sdu(&ertm, "wxyz", 4);
    ble_br_l2cap_ertm_test_util_verify_rx(1, "wxyz", 4);
    ble_br_test_util_ertm_verify_tx_sframe(&ertm, BLE_BR_L2CAP_ERTM_TEST_RR, 1, 0, 0);

    ble_br_l2cap_ertm_test_util_close(&ertm);

    /*** Only the peer does: there is one. */
    cfg.no_fcs = 1;
    ble_br_l2cap_ertm_test_util_open_cfg(&ertm, &cfg, BLE_BR_L2CAP_MODE_ERTM);
    TEST_ASSERT(ertm.fcs);

    rc = ble_br_l2cap_ertm_test_util_send("abc", 3);
    TEST_ASSERT(rc == 0);
    ble_br_test_util_ertm_verify_tx_sdu(&ertm, &len);
    TEST_ASSERT(len == 3);

    ble_br_test_util_ertm_rx_sdu(&ertm, "wxyz", 4);
    ble_br_l2cap_ertm_test_util_verify_rx(1, "wxyz", 4);
    ble_br_test_util_ertm_verify_tx_sframe(&ertm, BLE_BR_L2CAP_ERTM_TEST_RR, 1, 0, 0);

    ble_br_l2cap_ertm_test_util_close(&ertm);

    /*** The host does not propose it to a peer that knows no such option. */
    ble_br_l2cap_ertm_test_util_init();
    ble_br_l2cap_ertm_test_util_connect(
        &chan, BLE_BR_L2CAP_MODE_ERTM | BLE_BR_L2CAP_MODE_F_NO_FCS, 0x0050);
    ble_br_test_util_l2cap_rx_info_rsp(2, 0x00000008);

    cfg.info = 0;
    ble_br_test_util_ertm_config(&ertm, &chan, &cfg, 0);
    TEST_ASSERT(ble_br_l2cap_ertm_test_connected_cnt == 1);
    ertm.fcs = 1;

    rc = ble_br_l2cap_ertm_test_util_send("abc", 3);
    TEST_ASSERT(rc == 0);
    ble_br_test_util_ertm_verify_tx_sdu(&ertm, &len);
    TEST_ASSERT(len == 3);

    ble_br_l2cap_ertm_test_util_close(&ertm);
}

TEST_CASE_SELF(ble_br_l2cap_ertm_test_config_unknown_opts)
{
    struct ble_br_test_util_ertm_cfg cfg = ble_br_l2cap_ertm_test_cfg;
    struct ble_br_test_util_chan chan;
    struct ble_br_test_util_ertm ertm;
    const uint8_t *cmd;
    uint8_t buf[6 + 2];
    uint8_t ident;
    uint16_t len;
    int rc;

    /*** The peer says it does FCS options and knows none: the host asks
     * again with no such option, and frames have an FCS.
     */
    ble_br_l2cap_ertm_test_util_init();
    ble_br_l2cap_ertm_test_util_connect(
        &chan, BLE_BR_L2CAP_MODE_ERTM | BLE_BR_L2CAP_MODE_F_NO_FCS, 0x0050);
    ble_br_test_util_l2cap_rx_info_rsp(2, BLE_BR_TEST_UTIL_FEAT_ERTM);

    cmd = ble_br_test_util_verify_tx_sig(2, BLE_BR_TEST_UTIL_SIG_CONFIG_REQ,
                                         &ident, 4 + 4 + 11 + 3);
    TEST_ASSERT(cmd[19] == 0x05);

    put_le16(buf + 0, chan.our_cid);
    put_le16(buf + 2, 0);
    put_le16(buf + 4, 3);
    buf[6] = 0x05;
    buf[7] = 0;
    ble_br_test_util_rx_sig(2, BLE_BR_TEST_UTIL_SIG_CONFIG_RSP, ident, buf, sizeof buf);

    cfg.info = 0;
    cfg.no_fcs = 1;
    ble_br_test_util_ertm_config(&ertm, &chan, &cfg, 0);
    TEST_ASSERT(ble_br_l2cap_ertm_test_connected_cnt == 1);
    TEST_ASSERT(ble_br_l2cap_ertm_test_connected_status == 0);
    ertm.fcs = 1;

    rc = ble_br_l2cap_ertm_test_util_send("abc", 3);
    TEST_ASSERT(rc == 0);
    ble_br_test_util_ertm_verify_tx_sdu(&ertm, &len);
    TEST_ASSERT(len == 3);

    ble_br_l2cap_ertm_test_util_close(&ertm);

    /*** The peer knows none of the options that are left: the peer is told
     * the channel is closed.
     */
    ble_br_l2cap_ertm_test_util_init();
    ble_br_l2cap_ertm_test_util_connect(
        &chan, BLE_BR_L2CAP_MODE_ERTM | BLE_BR_L2CAP_MODE_F_NO_FCS, 0x0050);
    ble_br_test_util_l2cap_rx_info_rsp(2, BLE_BR_TEST_UTIL_FEAT_ERTM);

    ble_br_test_util_verify_tx_sig(2, BLE_BR_TEST_UTIL_SIG_CONFIG_REQ, &ident,
                                   4 + 4 + 11 + 3);
    ble_br_test_util_rx_sig(2, BLE_BR_TEST_UTIL_SIG_CONFIG_RSP, ident, buf, sizeof buf);

    ble_br_test_util_verify_tx_sig(2, BLE_BR_TEST_UTIL_SIG_CONFIG_REQ, &ident,
                                   4 + 4 + 11);
    ble_br_test_util_rx_sig(2, BLE_BR_TEST_UTIL_SIG_CONFIG_RSP, ident, buf, sizeof buf);

    ble_br_test_util_l2cap_verify_tx_disconnect(&chan);
    TEST_ASSERT(ble_br_l2cap_ertm_test_connected_cnt == 1);
    TEST_ASSERT(ble_br_l2cap_ertm_test_connected_status == BLE_HS_EREJECT);

    ble_br_test_util_verify_tx_none();
    ble_hs_test_util_assert_mbufs_freed(NULL);
}

/**
 * Receives a request to configure the channel and retrieves the result the
 * host gives it.
 */
static uint16_t
ble_br_l2cap_ertm_test_util_config_req(const struct ble_br_test_util_ertm *ertm,
                                       const uint8_t *opts, uint8_t opts_len,
                                       uint8_t exp_opts_len)
{
    const uint8_t *cmd;
    uint8_t buf[4 + 15];
    uint8_t rsp_ident;
    uint8_t ident;

    TEST_ASSERT_FATAL(opts_len <= 15);

    put_le16(buf + 0, ertm->chan.our_cid);
    put_le16(buf + 2, 0);
    memcpy(buf + 4, opts, opts_len);

    ident = ble_br_test_util_next_ident();
    ble_br_test_util_rx_sig(2, BLE_BR_TEST_UTIL_SIG_CONFIG_REQ, ident, buf,
                            4 + opts_len);

    cmd = ble_br_test_util_verify_tx_sig(2, BLE_BR_TEST_UTIL_SIG_CONFIG_RSP,
                                         &rsp_ident, 6 + exp_opts_len);
    TEST_ASSERT(rsp_ident == ident);
    TEST_ASSERT(get_le16(cmd + 0) == ertm->chan.peer_cid);

    return get_le16(cmd + 4);
}

TEST_CASE_SELF(ble_br_l2cap_ertm_test_reconfig)
{
    static const uint8_t mtu_100[] = { 0x01, 0x02, 0x64, 0x00 };
    /* An MTU of 200 and a window of one I-frame. */
    static const uint8_t mtu_200_window_1[] = {
        0x01, 0x02, 0xc8, 0x00,
        0x04, 0x09, 0x03, 0x01, 0x03, 0x00, 0x00, 0x00, 0x00, 0xa0, 0x02,
    };
    struct ble_br_test_util_ertm ertm;
    uint16_t result;
    int rc;

    ble_br_l2cap_ertm_test_util_open(&ertm);

    /*** The peer takes another MTU on a channel that is open, which stays
     * in its mode.
     */
    result = ble_br_l2cap_ertm_test_util_config_req(&ertm, mtu_100, sizeof mtu_100, 0);
    TEST_ASSERT(result == 0);
    TEST_ASSERT(ble_br_l2cap_chan_peer_mtu(ble_br_l2cap_ertm_test_chan) == 100);
    TEST_ASSERT(ble_br_l2cap_chan_mode(ble_br_l2cap_ertm_test_chan) ==
                BLE_BR_L2CAP_MODE_ERTM);

    /*** The peer asks for another window as an I-frame waits for its
     * acknowledgement: refused, and nothing changes.
     */
    rc = ble_br_l2cap_ertm_test_util_send("a", 1);
    TEST_ASSERT(rc == 0);
    ble_br_l2cap_ertm_test_util_verify_tx_iframe(&ertm, 0, 0, 0, "a", 1);

    result = ble_br_l2cap_ertm_test_util_config_req(&ertm, mtu_200_window_1,
                                                    sizeof mtu_200_window_1, 0);
    TEST_ASSERT(result == 2);
    TEST_ASSERT(ble_br_l2cap_chan_peer_mtu(ble_br_l2cap_ertm_test_chan) == 100);

    rc = ble_br_l2cap_ertm_test_util_send("b", 1);
    TEST_ASSERT(rc == 0);
    ble_br_l2cap_ertm_test_util_verify_tx_iframe(&ertm, 1, 0, 0, "b", 1);

    /*** All is acknowledged: the host takes the window. */
    ble_br_test_util_ertm_rx_sframe(&ertm, BLE_BR_L2CAP_ERTM_TEST_RR, 2, 0, 0);

    result = ble_br_l2cap_ertm_test_util_config_req(&ertm, mtu_200_window_1,
                                                    sizeof mtu_200_window_1, 11);
    TEST_ASSERT(result == 0);
    TEST_ASSERT(ble_br_l2cap_chan_peer_mtu(ble_br_l2cap_ertm_test_chan) == 200);

    rc = ble_br_l2cap_ertm_test_util_send("c", 1);
    TEST_ASSERT(rc == 0);
    rc = ble_br_l2cap_ertm_test_util_send("d", 1);
    TEST_ASSERT(rc == 0);
    ble_br_l2cap_ertm_test_util_verify_tx_iframe(&ertm, 2, 0, 0, "c", 1);
    ble_br_test_util_verify_tx_none();

    ble_br_test_util_ertm_rx_sframe(&ertm, BLE_BR_L2CAP_ERTM_TEST_RR, 3, 0, 0);
    ble_br_l2cap_ertm_test_util_verify_tx_iframe(&ertm, 3, 0, 0, "d", 1);
    ble_br_test_util_ertm_rx_sframe(&ertm, BLE_BR_L2CAP_ERTM_TEST_RR, 4, 0, 0);

    TEST_ASSERT(ble_br_l2cap_ertm_test_connected_cnt == 1);
    TEST_ASSERT(ble_br_l2cap_ertm_test_disconnected_cnt == 0);

    ble_br_l2cap_ertm_test_util_close(&ertm);
}

TEST_CASE_SELF(ble_br_l2cap_ertm_test_tx_window)
{
    struct ble_br_test_util_ertm_cfg cfg = ble_br_l2cap_ertm_test_cfg;
    struct ble_br_test_util_ertm ertm;
    uint8_t data[1];
    uint16_t ctrl;
    uint16_t len;
    int rc;
    int i;

    /*** A peer that takes two I-frames at a time. */
    cfg.tx_window = 2;
    ble_br_l2cap_ertm_test_util_open_cfg(&ertm, &cfg, BLE_BR_L2CAP_MODE_ERTM);

    for (i = 0; i < 4; i++) {
        data[0] = 'a' + i;
        rc = ble_br_l2cap_ertm_test_util_send(data, 1);
        TEST_ASSERT(rc == 0);
    }

    ble_br_l2cap_ertm_test_util_verify_tx_iframe(&ertm, 0, 0, 0, "a", 1);
    ble_br_l2cap_ertm_test_util_verify_tx_iframe(&ertm, 1, 0, 0, "b", 1);
    ble_br_test_util_verify_tx_none();

    /* An acknowledgement lets the next one go. */
    ble_br_test_util_ertm_rx_sframe(&ertm, BLE_BR_L2CAP_ERTM_TEST_RR, 1, 0, 0);
    ble_br_l2cap_ertm_test_util_verify_tx_iframe(&ertm, 2, 0, 0, "c", 1);
    ble_br_test_util_verify_tx_none();

    /* So does the one in an I-frame, which the I-frame it lets go
     * acknowledges.
     */
    ble_br_test_util_ertm_rx_iframe(&ertm, 0, 3,
                                    BLE_BR_L2CAP_ERTM_TEST_SAR_NONE, 0, "x", 1);
    ble_br_l2cap_ertm_test_util_verify_rx(1, "x", 1);
    ble_br_l2cap_ertm_test_util_verify_tx_iframe(&ertm, 3, 1, 0, "d", 1);
    ble_br_test_util_verify_tx_none();

    /* All is acknowledged: no timer is left. */
    ble_br_test_util_ertm_rx_sframe(&ertm, BLE_BR_L2CAP_ERTM_TEST_RR, 4, 0, 0);
    TEST_ASSERT(ble_br_test_util_time_advance(0) == BLE_HS_FOREVER);
    ble_br_test_util_verify_tx_none();

    ble_br_l2cap_ertm_test_util_close(&ertm);

    /*** A peer that takes more I-frames at a time than the host sends. */
    cfg.tx_window = 63;
    ble_br_l2cap_ertm_test_util_open_cfg(&ertm, &cfg, BLE_BR_L2CAP_MODE_ERTM);

    for (i = 0; i < MYNEWT_VAL(BLE_BREDR_L2CAP_ERTM_TX_WINDOW) + 2; i++) {
        data[0] = 'a' + i;
        rc = ble_br_l2cap_ertm_test_util_send(data, 1);
        TEST_ASSERT(rc == 0);
    }

    for (i = 0; i < MYNEWT_VAL(BLE_BREDR_L2CAP_ERTM_TX_WINDOW); i++) {
        data[0] = 'a' + i;
        ble_br_l2cap_ertm_test_util_verify_tx_iframe(&ertm, i, 0, 0, data, 1);
    }
    ble_br_test_util_verify_tx_none();

    ble_br_test_util_ertm_rx_sframe(&ertm, BLE_BR_L2CAP_ERTM_TEST_RR, i, 0, 0);
    ble_br_test_util_ertm_verify_tx(&ertm, &ctrl, &len);
    ble_br_test_util_ertm_verify_tx(&ertm, &ctrl, &len);
    ble_br_test_util_verify_tx_none();

    ble_br_test_util_ertm_rx_sframe(&ertm, BLE_BR_L2CAP_ERTM_TEST_RR, i + 2, 0, 0);

    /*** The sequence numbers wrap around. */
    ertm.req_seq = i + 2;
    for (i = 0; i < 70; i++) {
        data[0] = i;
        rc = ble_br_l2cap_ertm_test_util_send(data, 1);
        TEST_ASSERT(rc == 0);
        TEST_ASSERT(ble_br_test_util_ertm_verify_tx_sdu(&ertm, &len)[0] == i);
        TEST_ASSERT(len == 1);
        ble_br_test_util_rx_num_completed_pkts(2, 1);
    }
    TEST_ASSERT(ble_br_test_util_time_advance(0) == BLE_HS_FOREVER);

    ble_br_l2cap_ertm_test_util_close(&ertm);
}

TEST_CASE_SELF(ble_br_l2cap_ertm_test_tx_timeout)
{
    struct ble_br_test_util_ertm ertm;
    int32_t ticks_from_now;
    int rc;

    ble_br_l2cap_ertm_test_util_open(&ertm);

    /* Ensure timer is not set. */
    ticks_from_now = ble_br_test_util_time_advance(0);
    TEST_ASSERT(ticks_from_now == BLE_HS_FOREVER);

    rc = ble_br_l2cap_ertm_test_util_send("a", 1);
    TEST_ASSERT(rc == 0);
    rc = ble_br_l2cap_ertm_test_util_send("b", 1);
    TEST_ASSERT(rc == 0);
    ble_br_l2cap_ertm_test_util_verify_tx_iframe(&ertm, 0, 0, 0, "a", 1);
    ble_br_l2cap_ertm_test_util_verify_tx_iframe(&ertm, 1, 0, 0, "b", 1);

    /* Ensure timer will expire in two seconds. */
    ticks_from_now = ble_br_test_util_time_advance(0);
    TEST_ASSERT(ticks_from_now == (int32_t)ble_npl_time_ms_to_ticks32(
                                      BLE_BR_TEST_UTIL_ERTM_RETRANS_MS));

    /*** No acknowledgement comes: the host asks the peer what it got. */
    ble_br_l2cap_ertm_test_util_time_expire_ms(BLE_BR_TEST_UTIL_ERTM_RETRANS_MS);
    ble_br_test_util_ertm_verify_tx_sframe(&ertm, BLE_BR_L2CAP_ERTM_TEST_RR, 0, 1, 0);
    ble_br_test_util_verify_tx_none();

    /* Ensure the answer is awaited for twelve seconds. */
    ticks_from_now = ble_br_test_util_time_advance(0);
    TEST_ASSERT(ticks_from_now == (int32_t)ble_npl_time_ms_to_ticks32(
                                      BLE_BR_TEST_UTIL_ERTM_MONITOR_MS));

    /* A new SDU waits for it. */
    rc = ble_br_l2cap_ertm_test_util_send("c", 1);
    TEST_ASSERT(rc == 0);
    ble_br_test_util_verify_tx_none();

    /* So does an answer to something else. */
    ble_br_test_util_ertm_rx_sframe(&ertm, BLE_BR_L2CAP_ERTM_TEST_RR, 0, 0, 0);
    ble_br_test_util_verify_tx_none();

    /*** No answer comes: the host asks again. */
    ble_br_l2cap_ertm_test_util_time_expire_ms(BLE_BR_TEST_UTIL_ERTM_MONITOR_MS);
    ble_br_test_util_ertm_verify_tx_sframe(&ertm, BLE_BR_L2CAP_ERTM_TEST_RR, 0, 1, 0);

    /*** The peer got the first I-frame: the others go, the new one too. */
    ble_br_test_util_ertm_rx_sframe(&ertm, BLE_BR_L2CAP_ERTM_TEST_RR, 1, 0, 1);
    ble_br_l2cap_ertm_test_util_verify_tx_iframe(&ertm, 1, 0, 0, "b", 1);
    ble_br_l2cap_ertm_test_util_verify_tx_iframe(&ertm, 2, 0, 0, "c", 1);
    ble_br_test_util_verify_tx_none();

    /* Ensure the acknowledgement is awaited again. */
    ticks_from_now = ble_br_test_util_time_advance(0);
    TEST_ASSERT(ticks_from_now == (int32_t)ble_npl_time_ms_to_ticks32(
                                      BLE_BR_TEST_UTIL_ERTM_RETRANS_MS));

    ble_br_test_util_ertm_rx_sframe(&ertm, BLE_BR_L2CAP_ERTM_TEST_RR, 3, 0, 0);
    TEST_ASSERT(ble_br_test_util_time_advance(0) == BLE_HS_FOREVER);

    /*** The answer to a poll carries data: it is taken like any other. */
    rc = ble_br_l2cap_ertm_test_util_send("d", 1);
    TEST_ASSERT(rc == 0);
    ble_br_l2cap_ertm_test_util_verify_tx_iframe(&ertm, 3, 0, 0, "d", 1);

    ble_br_l2cap_ertm_test_util_time_advance_ms(BLE_BR_TEST_UTIL_ERTM_RETRANS_MS);
    ble_br_test_util_ertm_verify_tx_sframe(&ertm, BLE_BR_L2CAP_ERTM_TEST_RR, 0, 1, 0);

    ble_br_test_util_ertm_rx_iframe(&ertm, 0, 3,
                                    BLE_BR_L2CAP_ERTM_TEST_SAR_NONE, 1, "x", 1);
    ble_br_l2cap_ertm_test_util_verify_rx(1, "x", 1);
    ble_br_l2cap_ertm_test_util_verify_tx_iframe(&ertm, 3, 1, 0, "d", 1);
    ble_br_test_util_verify_tx_none();

    ble_br_test_util_ertm_rx_sframe(&ertm, BLE_BR_L2CAP_ERTM_TEST_RR, 4, 0, 0);
    TEST_ASSERT(ble_br_test_util_time_advance(0) == BLE_HS_FOREVER);

    ble_br_l2cap_ertm_test_util_close(&ertm);
}

TEST_CASE_SELF(ble_br_l2cap_ertm_test_tx_rej)
{
    struct ble_br_test_util_ertm ertm;
    int rc;

    ble_br_l2cap_ertm_test_util_open(&ertm);

    rc = ble_br_l2cap_ertm_test_util_send("a", 1);
    TEST_ASSERT(rc == 0);
    rc = ble_br_l2cap_ertm_test_util_send("b", 1);
    TEST_ASSERT(rc == 0);
    rc = ble_br_l2cap_ertm_test_util_send("c", 1);
    TEST_ASSERT(rc == 0);
    ble_br_l2cap_ertm_test_util_verify_tx_iframe(&ertm, 0, 0, 0, "a", 1);
    ble_br_l2cap_ertm_test_util_verify_tx_iframe(&ertm, 1, 0, 0, "b", 1);
    ble_br_l2cap_ertm_test_util_verify_tx_iframe(&ertm, 2, 0, 0, "c", 1);

    /*** The peer missed the second I-frame: all go again from that one. */
    ble_br_test_util_ertm_rx_sframe(&ertm, BLE_BR_L2CAP_ERTM_TEST_REJ, 1, 0, 0);
    ble_br_l2cap_ertm_test_util_verify_tx_iframe(&ertm, 1, 0, 0, "b", 1);
    ble_br_l2cap_ertm_test_util_verify_tx_iframe(&ertm, 2, 0, 0, "c", 1);
    ble_br_test_util_verify_tx_none();

    /*** It asks for the third one with a poll, which the I-frame answers. */
    ble_br_test_util_ertm_rx_sframe(&ertm, BLE_BR_L2CAP_ERTM_TEST_REJ, 2, 1, 0);
    ble_br_l2cap_ertm_test_util_verify_tx_iframe(&ertm, 2, 0, 1, "c", 1);
    ble_br_test_util_verify_tx_none();

    ble_br_test_util_ertm_rx_sframe(&ertm, BLE_BR_L2CAP_ERTM_TEST_RR, 3, 0, 0);
    TEST_ASSERT(ble_br_test_util_time_advance(0) == BLE_HS_FOREVER);

    /*** What went again while a poll waited does not go once more as the
     *   answer comes.
     */
    rc = ble_br_l2cap_ertm_test_util_send("d", 1);
    TEST_ASSERT(rc == 0);
    ble_br_l2cap_ertm_test_util_verify_tx_iframe(&ertm, 3, 0, 0, "d", 1);

    ble_br_l2cap_ertm_test_util_time_advance_ms(BLE_BR_TEST_UTIL_ERTM_RETRANS_MS);
    ble_br_test_util_ertm_verify_tx_sframe(&ertm, BLE_BR_L2CAP_ERTM_TEST_RR, 0, 1, 0);

    ble_br_test_util_ertm_rx_sframe(&ertm, BLE_BR_L2CAP_ERTM_TEST_REJ, 3, 0, 0);
    ble_br_l2cap_ertm_test_util_verify_tx_iframe(&ertm, 3, 0, 0, "d", 1);

    ble_br_test_util_ertm_rx_sframe(&ertm, BLE_BR_L2CAP_ERTM_TEST_RR, 3, 0, 1);
    ble_br_test_util_verify_tx_none();

    /*** The peer asks for an I-frame that was never sent: the channel is
     *   closed.
     */
    ble_br_test_util_ertm_rx_sframe(&ertm, BLE_BR_L2CAP_ERTM_TEST_REJ, 4, 0, 0);
    ble_br_l2cap_ertm_test_util_verify_dropped(&ertm);
}

TEST_CASE_SELF(ble_br_l2cap_ertm_test_tx_srej)
{
    struct ble_br_test_util_ertm ertm;
    int rc;

    ble_br_l2cap_ertm_test_util_open(&ertm);

    rc = ble_br_l2cap_ertm_test_util_send("a", 1);
    TEST_ASSERT(rc == 0);
    rc = ble_br_l2cap_ertm_test_util_send("b", 1);
    TEST_ASSERT(rc == 0);
    rc = ble_br_l2cap_ertm_test_util_send("c", 1);
    TEST_ASSERT(rc == 0);
    ble_br_l2cap_ertm_test_util_verify_tx_iframe(&ertm, 0, 0, 0, "a", 1);
    ble_br_l2cap_ertm_test_util_verify_tx_iframe(&ertm, 1, 0, 0, "b", 1);
    ble_br_l2cap_ertm_test_util_verify_tx_iframe(&ertm, 2, 0, 0, "c", 1);

    /*** The peer asks for one I-frame: only that one goes again, and
     *   nothing is acknowledged.
     */
    ble_br_test_util_ertm_rx_sframe(&ertm, BLE_BR_L2CAP_ERTM_TEST_SREJ, 1, 0, 0);
    ble_br_l2cap_ertm_test_util_verify_tx_iframe(&ertm, 1, 0, 0, "b", 1);
    ble_br_test_util_verify_tx_none();

    rc = ble_br_l2cap_ertm_test_util_send("d", 1);
    TEST_ASSERT(rc == 0);
    ble_br_l2cap_ertm_test_util_verify_tx_iframe(&ertm, 3, 0, 0, "d", 1);
    rc = ble_br_l2cap_ertm_test_util_send("e", 1);
    TEST_ASSERT(rc == 0);
    ble_br_test_util_verify_tx_none();

    /*** With a poll, what came before is acknowledged, and the I-frame
     *   answers.
     */
    ble_br_test_util_ertm_rx_sframe(&ertm, BLE_BR_L2CAP_ERTM_TEST_SREJ, 2, 1, 0);
    ble_br_l2cap_ertm_test_util_verify_tx_iframe(&ertm, 2, 0, 1, "c", 1);
    ble_br_l2cap_ertm_test_util_verify_tx_iframe(&ertm, 4, 0, 0, "e", 1);
    ble_br_test_util_verify_tx_none();

    /*** One that asks for an I-frame that is not waiting closes the
     *   channel.
     */
    ble_br_test_util_ertm_rx_sframe(&ertm, BLE_BR_L2CAP_ERTM_TEST_SREJ, 5, 0, 0);
    ble_br_l2cap_ertm_test_util_verify_dropped(&ertm);
}

TEST_CASE_SELF(ble_br_l2cap_ertm_test_tx_max_transmit)
{
    struct ble_br_test_util_ertm_cfg cfg = ble_br_l2cap_ertm_test_cfg;
    struct ble_br_test_util_ertm ertm;
    int rc;
    int i;

    /*** The peer never answers: the host asks twice, then gives up. */
    cfg.max_transmit = 2;
    ble_br_l2cap_ertm_test_util_open_cfg(&ertm, &cfg, BLE_BR_L2CAP_MODE_ERTM);

    rc = ble_br_l2cap_ertm_test_util_send("a", 1);
    TEST_ASSERT(rc == 0);
    ble_br_l2cap_ertm_test_util_verify_tx_iframe(&ertm, 0, 0, 0, "a", 1);

    ble_br_l2cap_ertm_test_util_time_advance_ms(BLE_BR_TEST_UTIL_ERTM_RETRANS_MS);
    ble_br_test_util_ertm_verify_tx_sframe(&ertm, BLE_BR_L2CAP_ERTM_TEST_RR, 0, 1, 0);
    ble_br_l2cap_ertm_test_util_time_advance_ms(BLE_BR_TEST_UTIL_ERTM_MONITOR_MS);
    ble_br_test_util_ertm_verify_tx_sframe(&ertm, BLE_BR_L2CAP_ERTM_TEST_RR, 0, 1, 0);
    TEST_ASSERT(ble_br_l2cap_ertm_test_disconnected_cnt == 0);

    ble_br_l2cap_ertm_test_util_time_advance_ms(BLE_BR_TEST_UTIL_ERTM_MONITOR_MS);
    ble_br_l2cap_ertm_test_util_verify_dropped(&ertm);

    /*** The peer keeps missing an I-frame: it goes twice, then the host
     *   gives up.
     */
    ble_br_l2cap_ertm_test_util_open_cfg(&ertm, &cfg, BLE_BR_L2CAP_MODE_ERTM);

    rc = ble_br_l2cap_ertm_test_util_send("a", 1);
    TEST_ASSERT(rc == 0);
    ble_br_l2cap_ertm_test_util_verify_tx_iframe(&ertm, 0, 0, 0, "a", 1);

    ble_br_test_util_ertm_rx_sframe(&ertm, BLE_BR_L2CAP_ERTM_TEST_REJ, 0, 0, 0);
    ble_br_l2cap_ertm_test_util_verify_tx_iframe(&ertm, 0, 0, 0, "a", 1);
    TEST_ASSERT(ble_br_l2cap_ertm_test_disconnected_cnt == 0);

    ble_br_test_util_ertm_rx_sframe(&ertm, BLE_BR_L2CAP_ERTM_TEST_REJ, 0, 0, 0);
    ble_br_l2cap_ertm_test_util_verify_dropped(&ertm);

    /*** An I-frame that may go only once does not go again. */
    cfg.max_transmit = 1;
    ble_br_l2cap_ertm_test_util_open_cfg(&ertm, &cfg, BLE_BR_L2CAP_MODE_ERTM);

    rc = ble_br_l2cap_ertm_test_util_send("a", 1);
    TEST_ASSERT(rc == 0);
    ble_br_l2cap_ertm_test_util_verify_tx_iframe(&ertm, 0, 0, 0, "a", 1);

    ble_br_l2cap_ertm_test_util_time_advance_ms(BLE_BR_TEST_UTIL_ERTM_RETRANS_MS);
    ble_br_test_util_ertm_verify_tx_sframe(&ertm, BLE_BR_L2CAP_ERTM_TEST_RR, 0, 1, 0);

    ble_br_test_util_ertm_rx_sframe(&ertm, BLE_BR_L2CAP_ERTM_TEST_RR, 0, 0, 1);
    ble_br_l2cap_ertm_test_util_verify_dropped(&ertm);

    /*** A peer that sets no limit gets what it asks for. */
    cfg.max_transmit = 0;
    ble_br_l2cap_ertm_test_util_open_cfg(&ertm, &cfg, BLE_BR_L2CAP_MODE_ERTM);

    rc = ble_br_l2cap_ertm_test_util_send("a", 1);
    TEST_ASSERT(rc == 0);
    ble_br_l2cap_ertm_test_util_verify_tx_iframe(&ertm, 0, 0, 0, "a", 1);

    for (i = 0; i < 300; i++) {
        ble_br_test_util_ertm_rx_sframe(&ertm, BLE_BR_L2CAP_ERTM_TEST_REJ, 0, 0, 0);
        ble_br_l2cap_ertm_test_util_verify_tx_iframe(&ertm, 0, 0, 0, "a", 1);
        ble_br_test_util_rx_num_completed_pkts(2, 1);
    }

    ble_br_l2cap_ertm_test_util_time_advance_ms(BLE_BR_TEST_UTIL_ERTM_RETRANS_MS);
    for (i = 0; i < 300; i++) {
        ble_br_test_util_ertm_verify_tx_sframe(&ertm, BLE_BR_L2CAP_ERTM_TEST_RR,
                                               0, 1, 0);
        ble_br_test_util_rx_num_completed_pkts(2, 1);
        ble_br_l2cap_ertm_test_util_time_advance_ms(BLE_BR_TEST_UTIL_ERTM_MONITOR_MS);
    }
    ble_br_test_util_ertm_verify_tx_sframe(&ertm, BLE_BR_L2CAP_ERTM_TEST_RR, 0, 1, 0);
    TEST_ASSERT(ble_br_l2cap_ertm_test_disconnected_cnt == 0);

    ble_br_l2cap_ertm_test_util_close(&ertm);
}

TEST_CASE_SELF(ble_br_l2cap_ertm_test_rx_seq)
{
    struct ble_br_test_util_ertm ertm;
    uint8_t data[1];
    int i;

    ble_br_l2cap_ertm_test_util_open(&ertm);

    /*** In sequence. */
    ble_br_test_util_ertm_rx_iframe(&ertm, 0, 0,
                                    BLE_BR_L2CAP_ERTM_TEST_SAR_NONE, 0, "a", 1);
    ble_br_l2cap_ertm_test_util_verify_rx(1, "a", 1);
    ble_br_test_util_ertm_verify_tx_sframe(&ertm, BLE_BR_L2CAP_ERTM_TEST_RR, 1, 0, 0);

    /*** Again: dropped. */
    ble_br_test_util_ertm_rx_iframe(&ertm, 0, 0,
                                    BLE_BR_L2CAP_ERTM_TEST_SAR_NONE, 0, "a", 1);
    TEST_ASSERT(ble_br_l2cap_ertm_test_rx_cnt == 1);
    ble_br_test_util_verify_tx_none();

    /*** Ahead: dropped, and the missing one is asked for, once. */
    ble_br_test_util_ertm_rx_iframe(&ertm, 2, 0,
                                    BLE_BR_L2CAP_ERTM_TEST_SAR_NONE, 0, "c", 1);
    TEST_ASSERT(ble_br_l2cap_ertm_test_rx_cnt == 1);
    ble_br_test_util_ertm_verify_tx_sframe(&ertm, BLE_BR_L2CAP_ERTM_TEST_REJ,
                                           1, 0, 0);

    ble_br_test_util_ertm_rx_iframe(&ertm, 3, 0,
                                    BLE_BR_L2CAP_ERTM_TEST_SAR_NONE, 0, "d", 1);
    TEST_ASSERT(ble_br_l2cap_ertm_test_rx_cnt == 1);
    ble_br_test_util_verify_tx_none();

    /* A peer that asks gets told what is expected. */
    ble_br_test_util_ertm_rx_sframe(&ertm, BLE_BR_L2CAP_ERTM_TEST_RR, 0, 1, 0);
    ble_br_test_util_ertm_verify_tx_sframe(&ertm, BLE_BR_L2CAP_ERTM_TEST_RR, 1, 0, 1);

    /* The peer sends from the missing one on. */
    for (i = 1; i < 4; i++) {
        data[0] = 'a' + i;
        ble_br_test_util_ertm_rx_iframe(
            &ertm, i, 0, BLE_BR_L2CAP_ERTM_TEST_SAR_NONE, 0, data, 1);
        ble_br_l2cap_ertm_test_util_verify_rx(i + 1, data, 1);
        ble_br_test_util_ertm_verify_tx_sframe(&ertm, BLE_BR_L2CAP_ERTM_TEST_RR,
                                               i + 1, 0, 0);
    }

    /* The next one that is missing is asked for too. */
    ble_br_test_util_ertm_rx_iframe(&ertm, 5, 0,
                                    BLE_BR_L2CAP_ERTM_TEST_SAR_NONE, 0, "f", 1);
    ble_br_test_util_ertm_verify_tx_sframe(&ertm, BLE_BR_L2CAP_ERTM_TEST_REJ,
                                           4, 0, 0);
    ble_br_test_util_ertm_rx_iframe(&ertm, 4, 0,
                                    BLE_BR_L2CAP_ERTM_TEST_SAR_NONE, 0, "e", 1);
    ble_br_l2cap_ertm_test_util_verify_rx(5, "e", 1);
    ble_br_test_util_ertm_verify_tx_sframe(&ertm, BLE_BR_L2CAP_ERTM_TEST_RR, 5, 0, 0);

    /*** Further ahead than the peer may send: dropped. */
    ble_br_test_util_ertm_rx_iframe(
        &ertm, 5 + MYNEWT_VAL(BLE_BREDR_L2CAP_ERTM_RX_WINDOW), 0,
        BLE_BR_L2CAP_ERTM_TEST_SAR_NONE, 0, "z", 1);
    ble_br_test_util_ertm_rx_iframe(&ertm, 5 + 32, 0,
                                    BLE_BR_L2CAP_ERTM_TEST_SAR_NONE, 0, "z", 1);
    TEST_ASSERT(ble_br_l2cap_ertm_test_rx_cnt == 5);
    ble_br_test_util_verify_tx_none();

    /*** The sequence numbers wrap around. */
    for (i = 5; i < 140; i++) {
        data[0] = i;
        ble_br_test_util_ertm_rx_iframe(
            &ertm, i & 0x3f, 0, BLE_BR_L2CAP_ERTM_TEST_SAR_NONE, 0, data, 1);
        ble_br_l2cap_ertm_test_util_verify_rx(i + 1, data, 1);
        ble_br_test_util_ertm_verify_tx_sframe(&ertm, BLE_BR_L2CAP_ERTM_TEST_RR,
                                               (i + 1) & 0x3f, 0, 0);
        ble_br_test_util_rx_num_completed_pkts(2, 1);
    }

    TEST_ASSERT(ble_br_l2cap_ertm_test_disconnected_cnt == 0);
    ble_br_l2cap_ertm_test_util_close(&ertm);
}

TEST_CASE_SELF(ble_br_l2cap_ertm_test_rx_rnr_poll)
{
    struct ble_br_test_util_ertm_cfg cfg = ble_br_l2cap_ertm_test_cfg;
    struct ble_br_test_util_ertm ertm;
    int rc;

    cfg.tx_window = 2;
    ble_br_l2cap_ertm_test_util_open_cfg(&ertm, &cfg, BLE_BR_L2CAP_MODE_ERTM);

    rc = ble_br_l2cap_ertm_test_util_send("a", 1);
    TEST_ASSERT(rc == 0);
    ble_br_l2cap_ertm_test_util_verify_tx_iframe(&ertm, 0, 0, 0, "a", 1);

    /*** The peer is busy: nothing goes, and no timer runs. */
    ble_br_test_util_ertm_rx_sframe(&ertm, BLE_BR_L2CAP_ERTM_TEST_RNR, 0, 0, 0);
    TEST_ASSERT(ble_br_test_util_time_advance(0) == BLE_HS_FOREVER);

    rc = ble_br_l2cap_ertm_test_util_send("b", 1);
    TEST_ASSERT(rc == 0);
    ble_br_test_util_verify_tx_none();

    /* It asks while busy: the host tells what it expects. */
    ble_br_test_util_ertm_rx_sframe(&ertm, BLE_BR_L2CAP_ERTM_TEST_RNR, 1, 1, 0);
    ble_br_test_util_ertm_verify_tx_sframe(&ertm, BLE_BR_L2CAP_ERTM_TEST_RR, 0, 0, 1);
    ble_br_test_util_verify_tx_none();

    /*** The peer is ready again: what waited goes. */
    ble_br_test_util_ertm_rx_sframe(&ertm, BLE_BR_L2CAP_ERTM_TEST_RR, 1, 0, 0);
    ble_br_l2cap_ertm_test_util_verify_tx_iframe(&ertm, 1, 0, 0, "b", 1);
    ble_br_test_util_verify_tx_none();

    /* Busy with an I-frame not acknowledged: its timer starts again once
     * the peer is ready.
     */
    ble_br_test_util_ertm_rx_sframe(&ertm, BLE_BR_L2CAP_ERTM_TEST_RNR, 1, 0, 0);
    TEST_ASSERT(ble_br_test_util_time_advance(0) == BLE_HS_FOREVER);
    ble_br_test_util_ertm_rx_sframe(&ertm, BLE_BR_L2CAP_ERTM_TEST_RR, 1, 0, 0);
    TEST_ASSERT(ble_br_test_util_time_advance(0) ==
                (int32_t)ble_npl_time_ms_to_ticks32(BLE_BR_TEST_UTIL_ERTM_RETRANS_MS));
    ble_br_test_util_verify_tx_none();

    /*** A poll is answered with an RR if no I-frame waits. */
    ble_br_test_util_ertm_rx_sframe(&ertm, BLE_BR_L2CAP_ERTM_TEST_RR, 2, 1, 0);
    ble_br_test_util_ertm_verify_tx_sframe(&ertm, BLE_BR_L2CAP_ERTM_TEST_RR, 0, 0, 1);
    ble_br_test_util_verify_tx_none();

    /*** And with the first of the I-frames that wait, if some do. */
    rc = ble_br_l2cap_ertm_test_util_send("c", 1);
    TEST_ASSERT(rc == 0);
    rc = ble_br_l2cap_ertm_test_util_send("d", 1);
    TEST_ASSERT(rc == 0);
    rc = ble_br_l2cap_ertm_test_util_send("e", 1);
    TEST_ASSERT(rc == 0);
    rc = ble_br_l2cap_ertm_test_util_send("f", 1);
    TEST_ASSERT(rc == 0);
    ble_br_l2cap_ertm_test_util_verify_tx_iframe(&ertm, 2, 0, 0, "c", 1);
    ble_br_l2cap_ertm_test_util_verify_tx_iframe(&ertm, 3, 0, 0, "d", 1);
    ble_br_test_util_verify_tx_none();

    ble_br_test_util_ertm_rx_sframe(&ertm, BLE_BR_L2CAP_ERTM_TEST_RR, 4, 1, 0);
    ble_br_l2cap_ertm_test_util_verify_tx_iframe(&ertm, 4, 0, 1, "e", 1);
    ble_br_l2cap_ertm_test_util_verify_tx_iframe(&ertm, 5, 0, 0, "f", 1);
    ble_br_test_util_verify_tx_none();

    /*** Frames with a final bit that answers nothing, or with the poll bit
     *   too, are dropped.
     */
    ble_br_test_util_ertm_rx_sframe(&ertm, BLE_BR_L2CAP_ERTM_TEST_RR, 6, 0, 1);
    ble_br_test_util_ertm_rx_sframe(&ertm, BLE_BR_L2CAP_ERTM_TEST_RR, 6, 1, 1);
    ble_br_test_util_ertm_rx_iframe(&ertm, 0, 6,
                                    BLE_BR_L2CAP_ERTM_TEST_SAR_NONE, 1, "x", 1);
    TEST_ASSERT(ble_br_l2cap_ertm_test_rx_cnt == 0);
    ble_br_test_util_verify_tx_none();

    /* Nothing was acknowledged. */
    ble_br_l2cap_ertm_test_util_time_advance_ms(BLE_BR_TEST_UTIL_ERTM_RETRANS_MS);
    ble_br_test_util_ertm_verify_tx_sframe(&ertm, BLE_BR_L2CAP_ERTM_TEST_RR, 0, 1, 0);

    /* A poll of the peer is answered while the host waits for its own. */
    ble_br_test_util_ertm_rx_sframe(&ertm, BLE_BR_L2CAP_ERTM_TEST_RR, 4, 1, 0);
    ble_br_test_util_ertm_verify_tx_sframe(&ertm, BLE_BR_L2CAP_ERTM_TEST_RR, 0, 0, 1);

    ble_br_test_util_ertm_rx_sframe(&ertm, BLE_BR_L2CAP_ERTM_TEST_RR, 6, 0, 1);
    ble_br_test_util_verify_tx_none();
    TEST_ASSERT(ble_br_test_util_time_advance(0) == BLE_HS_FOREVER);

    ble_br_l2cap_ertm_test_util_close(&ertm);
}

TEST_CASE_SELF(ble_br_l2cap_ertm_test_tx_sar)
{
    struct ble_br_test_util_ertm_cfg cfg = ble_br_l2cap_ertm_test_cfg;
    struct ble_br_test_util_ertm ertm;
    uint8_t data[MYNEWT_VAL(BLE_BREDR_L2CAP_MTU) + 1];
    const uint8_t *payload;
    uint16_t len;
    int rc;
    int i;

    for (i = 0; i < (int)sizeof data; i++) {
        data[i] = i;
    }

    /*** A peer that takes ten bytes in an I-frame, three at a time. */
    cfg.tx_window = 3;
    cfg.mps = 10;
    ble_br_l2cap_ertm_test_util_open_cfg(&ertm, &cfg, BLE_BR_L2CAP_MODE_ERTM);

    /* An SDU that fits goes as it is. */
    rc = ble_br_l2cap_ertm_test_util_send(data, 10);
    TEST_ASSERT(rc == 0);
    ble_br_l2cap_ertm_test_util_verify_tx_iframe(&ertm, 0, 0, 0, data, 10);

    /* A larger one goes in segments, the first one with its length. */
    rc = ble_br_l2cap_ertm_test_util_send(data, 35);
    TEST_ASSERT(rc == 0);

    payload = ble_br_test_util_ertm_verify_tx_iframe(
        &ertm, 1, 0, BLE_BR_L2CAP_ERTM_TEST_SAR_START, 0, &len);
    TEST_ASSERT_FATAL(len == 2 + 10);
    TEST_ASSERT(get_le16(payload) == 35);
    TEST_ASSERT(memcmp(payload + 2, data, 10) == 0);

    payload = ble_br_test_util_ertm_verify_tx_iframe(
        &ertm, 2, 0, BLE_BR_L2CAP_ERTM_TEST_SAR_CONTINUE, 0, &len);
    TEST_ASSERT_FATAL(len == 10);
    TEST_ASSERT(memcmp(payload, data + 10, 10) == 0);
    ble_br_test_util_verify_tx_none();

    ble_br_test_util_ertm_rx_sframe(&ertm, BLE_BR_L2CAP_ERTM_TEST_RR, 3, 0, 0);

    payload = ble_br_test_util_ertm_verify_tx_iframe(
        &ertm, 3, 0, BLE_BR_L2CAP_ERTM_TEST_SAR_CONTINUE, 0, &len);
    TEST_ASSERT_FATAL(len == 10);
    TEST_ASSERT(memcmp(payload, data + 20, 10) == 0);

    payload = ble_br_test_util_ertm_verify_tx_iframe(
        &ertm, 4, 0, BLE_BR_L2CAP_ERTM_TEST_SAR_END, 0, &len);
    TEST_ASSERT_FATAL(len == 5);
    TEST_ASSERT(memcmp(payload, data + 30, 5) == 0);
    ble_br_test_util_verify_tx_none();

    ble_br_test_util_ertm_rx_sframe(&ertm, BLE_BR_L2CAP_ERTM_TEST_RR, 5, 0, 0);

    /* A segment goes again as it went. */
    rc = ble_br_l2cap_ertm_test_util_send(data, 11);
    TEST_ASSERT(rc == 0);
    ble_br_test_util_tx_queue_clear();

    ble_br_test_util_ertm_rx_sframe(&ertm, BLE_BR_L2CAP_ERTM_TEST_REJ, 5, 0, 0);
    payload = ble_br_test_util_ertm_verify_tx_iframe(
        &ertm, 5, 0, BLE_BR_L2CAP_ERTM_TEST_SAR_START, 0, &len);
    TEST_ASSERT_FATAL(len == 2 + 10);
    TEST_ASSERT(get_le16(payload) == 11);
    payload = ble_br_test_util_ertm_verify_tx_iframe(
        &ertm, 6, 0, BLE_BR_L2CAP_ERTM_TEST_SAR_END, 0, &len);
    TEST_ASSERT_FATAL(len == 1);
    TEST_ASSERT(payload[0] == data[10]);

    ble_br_l2cap_ertm_test_util_close(&ertm);

    /*** A peer that takes more in an I-frame than the host sends. */
    cfg.mps = 2000;
    ble_br_l2cap_ertm_test_util_open_cfg(&ertm, &cfg, BLE_BR_L2CAP_MODE_ERTM);

    /* An SDU of the MTU of the peer, which is the largest one. */
    rc = ble_br_l2cap_ertm_test_util_send(data, 672);
    TEST_ASSERT(rc == 0);
    payload = ble_br_test_util_ertm_verify_tx_iframe(
        &ertm, 0, 0, BLE_BR_L2CAP_ERTM_TEST_SAR_NONE, 0, &len);
    TEST_ASSERT_FATAL(len == 672);
    TEST_ASSERT(memcmp(payload, data, 672) == 0);

    rc = ble_br_l2cap_ertm_test_util_send(data, 673);
    TEST_ASSERT(rc == BLE_HS_EINVAL);
    ble_br_test_util_verify_tx_none();

    /* An empty one. */
    rc = ble_br_l2cap_ertm_test_util_send(data, 0);
    TEST_ASSERT(rc == 0);
    ble_br_test_util_ertm_verify_tx_iframe(
        &ertm, 1, 0, BLE_BR_L2CAP_ERTM_TEST_SAR_NONE, 0, &len);
    TEST_ASSERT(len == 0);

    ble_br_l2cap_ertm_test_util_close(&ertm);
}

/**
 * Receives a segment of an SDU in sequence.
 */
static void
ble_br_l2cap_ertm_test_util_rx_seg(struct ble_br_test_util_ertm *ertm,
                                   uint8_t sar, const void *data, uint16_t len)
{
    ble_br_test_util_ertm_rx_iframe(ertm, ertm->tx_seq, 0, sar, 0, data, len);
    ertm->tx_seq = (ertm->tx_seq + 1) & 0x3f;
}

TEST_CASE_SELF(ble_br_l2cap_ertm_test_rx_sar)
{
    struct ble_br_test_util_ertm ertm;
    uint8_t data[2 + MYNEWT_VAL(BLE_BREDR_L2CAP_MTU) + 1];
    int i;

    for (i = 2; i < (int)sizeof data; i++) {
        data[i] = i;
    }

    /*** An SDU in three segments, each acknowledged. */
    ble_br_l2cap_ertm_test_util_open(&ertm);

    ble_br_l2cap_ertm_test_util_rx_seg(&ertm, BLE_BR_L2CAP_ERTM_TEST_SAR_START,
                                       "\x0a\x00"
                                       "abcd",
                                       6);
    ble_br_test_util_ertm_verify_tx_sframe(&ertm, BLE_BR_L2CAP_ERTM_TEST_RR, 1, 0, 0);
    ble_br_l2cap_ertm_test_util_rx_seg(&ertm, BLE_BR_L2CAP_ERTM_TEST_SAR_CONTINUE,
                                       "efg", 3);
    ble_br_test_util_ertm_verify_tx_sframe(&ertm, BLE_BR_L2CAP_ERTM_TEST_RR, 2, 0, 0);
    TEST_ASSERT(ble_br_l2cap_ertm_test_rx_cnt == 0);

    ble_br_l2cap_ertm_test_util_rx_seg(&ertm, BLE_BR_L2CAP_ERTM_TEST_SAR_END,
                                       "hij", 3);
    ble_br_test_util_ertm_verify_tx_sframe(&ertm, BLE_BR_L2CAP_ERTM_TEST_RR, 3, 0, 0);
    ble_br_l2cap_ertm_test_util_verify_rx(1, "abcdefghij", 10);

    /* The largest one there is, in segments of the largest size. */
    put_le16(data, MYNEWT_VAL(BLE_BREDR_L2CAP_MTU));
    ble_br_l2cap_ertm_test_util_rx_seg(&ertm, BLE_BR_L2CAP_ERTM_TEST_SAR_START,
                                       data, 2 + 671);
    ble_br_l2cap_ertm_test_util_rx_seg(&ertm, BLE_BR_L2CAP_ERTM_TEST_SAR_END,
                                       data + 2 + 671, 1);
    ble_br_l2cap_ertm_test_util_verify_rx(2, data + 2, 672);
    ble_br_test_util_tx_queue_clear();

    /* A segment that is missing does not end up in the SDU. */
    ble_br_l2cap_ertm_test_util_rx_seg(&ertm, BLE_BR_L2CAP_ERTM_TEST_SAR_START,
                                       "\x06\x00"
                                       "ab",
                                       4);
    ble_br_test_util_ertm_rx_iframe(&ertm, ertm.tx_seq + 1, 0,
                                    BLE_BR_L2CAP_ERTM_TEST_SAR_END, 0, "ef", 2);
    ble_br_l2cap_ertm_test_util_rx_seg(&ertm, BLE_BR_L2CAP_ERTM_TEST_SAR_CONTINUE,
                                       "cd", 2);
    ble_br_l2cap_ertm_test_util_rx_seg(&ertm, BLE_BR_L2CAP_ERTM_TEST_SAR_END, "ef", 2);
    ble_br_l2cap_ertm_test_util_verify_rx(3, "abcdef", 6);
    ble_br_test_util_tx_queue_clear();

    /*** An SDU that ends shorter than announced closes the channel. */
    ble_br_l2cap_ertm_test_util_rx_seg(&ertm, BLE_BR_L2CAP_ERTM_TEST_SAR_START,
                                       "\x0a\x00"
                                       "abcd",
                                       6);
    ble_br_test_util_tx_queue_clear();
    ble_br_l2cap_ertm_test_util_rx_seg(&ertm, BLE_BR_L2CAP_ERTM_TEST_SAR_END, "ef", 2);
    TEST_ASSERT(ble_br_l2cap_ertm_test_rx_cnt == 3);
    ble_br_l2cap_ertm_test_util_verify_dropped(&ertm);

    /*** So does one that ends longer. */
    ble_br_l2cap_ertm_test_util_open(&ertm);
    ble_br_l2cap_ertm_test_util_rx_seg(&ertm, BLE_BR_L2CAP_ERTM_TEST_SAR_START,
                                       "\x05\x00"
                                       "abcd",
                                       6);
    ble_br_test_util_tx_queue_clear();
    ble_br_l2cap_ertm_test_util_rx_seg(&ertm, BLE_BR_L2CAP_ERTM_TEST_SAR_END, "ef", 2);
    ble_br_l2cap_ertm_test_util_verify_dropped(&ertm);

    /*** One that goes on once it is as long as announced. */
    ble_br_l2cap_ertm_test_util_open(&ertm);
    ble_br_l2cap_ertm_test_util_rx_seg(&ertm, BLE_BR_L2CAP_ERTM_TEST_SAR_START,
                                       "\x06\x00"
                                       "abcd",
                                       6);
    ble_br_test_util_tx_queue_clear();
    ble_br_l2cap_ertm_test_util_rx_seg(&ertm, BLE_BR_L2CAP_ERTM_TEST_SAR_CONTINUE,
                                       "ef", 2);
    ble_br_l2cap_ertm_test_util_verify_dropped(&ertm);

    /*** One with no end: another SDU starts. */
    ble_br_l2cap_ertm_test_util_open(&ertm);
    ble_br_l2cap_ertm_test_util_rx_seg(&ertm, BLE_BR_L2CAP_ERTM_TEST_SAR_START,
                                       "\x0a\x00"
                                       "abcd",
                                       6);
    ble_br_test_util_tx_queue_clear();
    ble_br_l2cap_ertm_test_util_rx_seg(&ertm, BLE_BR_L2CAP_ERTM_TEST_SAR_START,
                                       "\x0a\x00"
                                       "abcd",
                                       6);
    ble_br_l2cap_ertm_test_util_verify_dropped(&ertm);

    ble_br_l2cap_ertm_test_util_open(&ertm);
    ble_br_l2cap_ertm_test_util_rx_seg(&ertm, BLE_BR_L2CAP_ERTM_TEST_SAR_START,
                                       "\x0a\x00"
                                       "abcd",
                                       6);
    ble_br_test_util_tx_queue_clear();
    ble_br_l2cap_ertm_test_util_rx_seg(&ertm, BLE_BR_L2CAP_ERTM_TEST_SAR_NONE,
                                       "ef", 2);
    TEST_ASSERT(ble_br_l2cap_ertm_test_rx_cnt == 0);
    ble_br_l2cap_ertm_test_util_verify_dropped(&ertm);

    /*** One with no start. */
    ble_br_l2cap_ertm_test_util_open(&ertm);
    ble_br_l2cap_ertm_test_util_rx_seg(&ertm, BLE_BR_L2CAP_ERTM_TEST_SAR_CONTINUE,
                                       "ab", 2);
    ble_br_l2cap_ertm_test_util_verify_dropped(&ertm);

    ble_br_l2cap_ertm_test_util_open(&ertm);
    ble_br_l2cap_ertm_test_util_rx_seg(&ertm, BLE_BR_L2CAP_ERTM_TEST_SAR_END, "ab", 2);
    TEST_ASSERT(ble_br_l2cap_ertm_test_rx_cnt == 0);
    ble_br_l2cap_ertm_test_util_verify_dropped(&ertm);

    /*** A start that is the whole SDU, or has no room for its length. */
    ble_br_l2cap_ertm_test_util_open(&ertm);
    ble_br_l2cap_ertm_test_util_rx_seg(&ertm, BLE_BR_L2CAP_ERTM_TEST_SAR_START,
                                       "\x04\x00"
                                       "abcd",
                                       6);
    TEST_ASSERT(ble_br_l2cap_ertm_test_rx_cnt == 0);
    ble_br_l2cap_ertm_test_util_verify_dropped(&ertm);

    ble_br_l2cap_ertm_test_util_open(&ertm);
    ble_br_l2cap_ertm_test_util_rx_seg(&ertm, BLE_BR_L2CAP_ERTM_TEST_SAR_START,
                                       "\x04", 1);
    ble_br_l2cap_ertm_test_util_verify_dropped(&ertm);

    /*** An SDU larger than the MTU of the host. */
    ble_br_l2cap_ertm_test_util_open(&ertm);
    put_le16(data, MYNEWT_VAL(BLE_BREDR_L2CAP_MTU) + 1);
    ble_br_l2cap_ertm_test_util_rx_seg(&ertm, BLE_BR_L2CAP_ERTM_TEST_SAR_START,
                                       data, 2 + 10);
    ble_br_l2cap_ertm_test_util_verify_dropped(&ertm);
}

TEST_CASE_SELF(ble_br_l2cap_ertm_test_rx_invalid)
{
    struct ble_br_test_util_ertm_cfg cfg = ble_br_l2cap_ertm_test_cfg;
    struct ble_br_test_util_ertm ertm;
    uint8_t data[MYNEWT_VAL(BLE_BREDR_L2CAP_ERTM_MPS) + 1];
    uint8_t pdu[8];
    int rc;

    memset(data, 0, sizeof data);

    /*** Frames with a wrong FCS are dropped. */
    ble_br_l2cap_ertm_test_util_open(&ertm);

    rc = ble_br_l2cap_ertm_test_util_send("a", 1);
    TEST_ASSERT(rc == 0);
    ble_br_l2cap_ertm_test_util_verify_tx_iframe(&ertm, 0, 0, 0, "a", 1);

    /* An I-frame, then an RR that acknowledges. */
    put_le16(pdu + 0, 0x0000);
    pdu[2] = 'x';
    put_le16(pdu + 3, 0x1234);
    ble_br_test_util_rx_l2cap(2, ertm.chan.our_cid, pdu, 5);

    put_le16(pdu + 0, 0x0101);
    put_le16(pdu + 2, 0x1234);
    ble_br_test_util_rx_l2cap(2, ertm.chan.our_cid, pdu, 4);

    TEST_ASSERT(ble_br_l2cap_ertm_test_rx_cnt == 0);
    TEST_ASSERT(ble_br_l2cap_ertm_test_disconnected_cnt == 0);
    ble_br_test_util_verify_tx_none();

    /* They changed nothing. */
    ble_br_test_util_ertm_rx_iframe(&ertm, 0, 1,
                                    BLE_BR_L2CAP_ERTM_TEST_SAR_NONE, 0, "x", 1);
    ble_br_l2cap_ertm_test_util_verify_rx(1, "x", 1);
    ble_br_test_util_ertm_verify_tx_sframe(&ertm, BLE_BR_L2CAP_ERTM_TEST_RR, 1, 0, 0);

    /*** A frame with no room for its fields closes the channel. */
    ble_br_test_util_rx_l2cap(2, ertm.chan.our_cid, pdu, 3);
    ble_br_l2cap_ertm_test_util_verify_dropped(&ertm);

    ble_br_l2cap_ertm_test_util_open(&ertm);
    ble_br_test_util_rx_l2cap(2, ertm.chan.our_cid, pdu, 0);
    ble_br_l2cap_ertm_test_util_verify_dropped(&ertm);

    /* With no FCS, the control field is all there has to be. */
    cfg.no_fcs = 1;
    ble_br_l2cap_ertm_test_util_open_cfg(
        &ertm, &cfg, BLE_BR_L2CAP_MODE_ERTM | BLE_BR_L2CAP_MODE_F_NO_FCS);
    put_le16(pdu, 0x0001);
    ble_br_test_util_rx_l2cap(2, ertm.chan.our_cid, pdu, 2);
    TEST_ASSERT(ble_br_l2cap_ertm_test_disconnected_cnt == 0);

    ble_br_test_util_rx_l2cap(2, ertm.chan.our_cid, pdu, 1);
    ble_br_l2cap_ertm_test_util_verify_dropped(&ertm);

    /*** So does an S-frame with a payload. */
    ble_br_l2cap_ertm_test_util_open(&ertm);
    ble_br_test_util_ertm_rx(&ertm, 0x0001, "x", 1);
    ble_br_l2cap_ertm_test_util_verify_dropped(&ertm);

    /*** An I-frame with a payload larger than the host takes. */
    ble_br_l2cap_ertm_test_util_open(&ertm);
    ble_br_test_util_ertm_rx_iframe(&ertm, 0, 0,
                                    BLE_BR_L2CAP_ERTM_TEST_SAR_NONE, 0, data,
                                    MYNEWT_VAL(BLE_BREDR_L2CAP_ERTM_MPS) + 1);
    TEST_ASSERT(ble_br_l2cap_ertm_test_rx_cnt == 0);
    ble_br_l2cap_ertm_test_util_verify_dropped(&ertm);

    /*** Frames that acknowledge what was not sent. */
    ble_br_l2cap_ertm_test_util_open(&ertm);
    ble_br_test_util_ertm_rx_sframe(&ertm, BLE_BR_L2CAP_ERTM_TEST_RR, 1, 0, 0);
    ble_br_l2cap_ertm_test_util_verify_dropped(&ertm);

    ble_br_l2cap_ertm_test_util_open(&ertm);
    ble_br_test_util_ertm_rx_sframe(&ertm, BLE_BR_L2CAP_ERTM_TEST_RNR, 63, 0, 0);
    ble_br_l2cap_ertm_test_util_verify_dropped(&ertm);

    ble_br_l2cap_ertm_test_util_open(&ertm);
    rc = ble_br_l2cap_ertm_test_util_send("a", 1);
    TEST_ASSERT(rc == 0);
    ble_br_test_util_tx_queue_clear();
    ble_br_test_util_ertm_rx_iframe(&ertm, 0, 2,
                                    BLE_BR_L2CAP_ERTM_TEST_SAR_NONE, 0, "x", 1);
    TEST_ASSERT(ble_br_l2cap_ertm_test_rx_cnt == 0);
    ble_br_l2cap_ertm_test_util_verify_dropped(&ertm);

    /*** A frame larger than any the host takes is dropped. */
    ble_br_l2cap_ertm_test_util_open(&ertm);
    put_le16(pdu + 0, MYNEWT_VAL(BLE_BREDR_L2CAP_MTU) + 7);
    put_le16(pdu + 2, ertm.chan.our_cid);
    rc = ble_br_test_util_rx_acl(2, BLE_HCI_PB_FIRST_FLUSH, pdu, 8);
    TEST_ASSERT(rc == 0);
    TEST_ASSERT(ble_br_l2cap_ertm_test_disconnected_cnt == 0);

    ble_br_l2cap_ertm_test_util_close(&ertm);
}

TEST_CASE_SELF(ble_br_l2cap_ertm_test_teardown)
{
    struct ble_br_test_util_ertm ertm;
    const uint8_t *cmd;
    uint8_t buf[4];
    uint8_t ident;
    int rc;
    int i;

    /*** The host closes a channel with frames that wait in both ways. */
    ble_br_l2cap_ertm_test_util_open(&ertm);

    for (i = 0; i < 8; i++) {
        rc = ble_br_l2cap_ertm_test_util_send("abcdefgh", 8);
        TEST_ASSERT(rc == 0);
    }
    ble_br_l2cap_ertm_test_util_rx_seg(&ertm, BLE_BR_L2CAP_ERTM_TEST_SAR_START,
                                       "\x0a\x00"
                                       "abcd",
                                       6);
    ble_br_test_util_tx_queue_clear();

    ble_br_l2cap_ertm_test_util_close(&ertm);

    /* Nothing goes anymore. */
    rc = ble_br_l2cap_ertm_test_util_send("a", 1);
    TEST_ASSERT(rc == BLE_HS_EINVAL);
    ble_br_l2cap_ertm_test_util_time_advance_ms(BLE_BR_TEST_UTIL_ERTM_MONITOR_MS);
    ble_br_test_util_verify_tx_none();

    /*** The peer closes it. */
    ble_br_l2cap_ertm_test_util_open(&ertm);

    for (i = 0; i < 8; i++) {
        rc = ble_br_l2cap_ertm_test_util_send("abcdefgh", 8);
        TEST_ASSERT(rc == 0);
    }
    ble_br_l2cap_ertm_test_util_rx_seg(&ertm, BLE_BR_L2CAP_ERTM_TEST_SAR_START,
                                       "\x0a\x00"
                                       "abcd",
                                       6);
    ble_br_test_util_tx_queue_clear();

    put_le16(buf + 0, ertm.chan.our_cid);
    put_le16(buf + 2, ertm.chan.peer_cid);
    ble_br_test_util_rx_sig(2, BLE_BR_TEST_UTIL_SIG_DISCONN_REQ,
                            ble_br_test_util_next_ident(), buf, sizeof buf);
    cmd = ble_br_test_util_verify_tx_sig(2, BLE_BR_TEST_UTIL_SIG_DISCONN_RSP,
                                         &ident, 4);
    TEST_ASSERT(get_le16(cmd + 0) == ertm.chan.our_cid);
    TEST_ASSERT(ble_br_l2cap_ertm_test_disconnected_cnt == 1);

    TEST_ASSERT(ble_br_test_util_time_advance(0) == BLE_HS_FOREVER);
    ble_br_test_util_verify_tx_none();
    ble_hs_test_util_assert_mbufs_freed(NULL);

    /*** The connection is lost. */
    ble_br_l2cap_ertm_test_util_open(&ertm);

    for (i = 0; i < 8; i++) {
        rc = ble_br_l2cap_ertm_test_util_send("abcdefgh", 8);
        TEST_ASSERT(rc == 0);
    }
    ble_br_l2cap_ertm_test_util_rx_seg(&ertm, BLE_BR_L2CAP_ERTM_TEST_SAR_START,
                                       "\x0a\x00"
                                       "abcd",
                                       6);
    ble_br_test_util_tx_queue_clear();

    ble_hs_test_util_hci_rx_disconn_complete_event(2, 0, BLE_ERR_CONN_SPVN_TMO);
    TEST_ASSERT(ble_br_l2cap_ertm_test_disconnected_cnt == 1);

    TEST_ASSERT(ble_br_test_util_time_advance(0) == BLE_HS_FOREVER);
    ble_br_test_util_verify_tx_none();
    ble_hs_test_util_assert_mbufs_freed(NULL);

    /*** The owner closes the channel as it gets an SDU. */
    ble_br_l2cap_ertm_test_util_open(&ertm);

    rc = ble_br_l2cap_ertm_test_util_send("a", 1);
    TEST_ASSERT(rc == 0);
    ble_br_test_util_tx_queue_clear();

    ble_br_l2cap_ertm_test_rx_close = 1;
    ble_br_test_util_ertm_rx_sdu(&ertm, "x", 1);
    ble_br_l2cap_ertm_test_util_verify_rx(1, "x", 1);

    ble_br_test_util_l2cap_verify_tx_disconnect(&ertm.chan);
    TEST_ASSERT(ble_br_l2cap_ertm_test_disconnected_cnt == 0);
    TEST_ASSERT(ble_br_test_util_time_advance(0) == BLE_HS_FOREVER);
    ble_br_test_util_verify_tx_none();
    ble_hs_test_util_assert_mbufs_freed(NULL);

    /*** The owner answers as it gets an SDU: the answer acknowledges it. */
    ble_br_l2cap_ertm_test_util_open(&ertm);

    ble_br_l2cap_ertm_test_rx_reply = 1;
    ble_br_test_util_ertm_rx_sdu(&ertm, "x", 1);
    ble_br_l2cap_ertm_test_util_verify_rx(1, "x", 1);
    ble_br_l2cap_ertm_test_util_verify_tx_iframe(&ertm, 0, 1, 0, "reply", 5);
    ble_br_test_util_verify_tx_none();

    ble_br_l2cap_ertm_test_util_close(&ertm);
}

TEST_CASE_SELF(ble_br_l2cap_ertm_test_acl_credits)
{
    struct ble_br_test_util_chan chan;
    struct ble_br_test_util_ertm ertm;
    uint8_t data[100];
    int rc;
    int i;

    for (i = 0; i < (int)sizeof data; i++) {
        data[i] = i;
    }

    /*** A controller that takes two packets of 64 bytes at a time. */
    ble_br_test_util_init_buf(64, 2, 0);
    ble_br_l2cap_ertm_test_chan = NULL;
    ble_br_l2cap_ertm_test_connected_cnt = 0;
    ble_br_l2cap_ertm_test_disconnected_cnt = 0;
    ble_br_test_util_create_conn(2, ble_br_l2cap_ertm_test_addr, 0);

    rc = ble_br_l2cap_connect(2, BLE_BR_L2CAP_ERTM_TEST_PSM,
                              BLE_BR_L2CAP_MODE_ERTM, &ble_br_l2cap_ertm_test_ops,
                              &ble_br_l2cap_ertm_test_cb_arg,
                              &ble_br_l2cap_ertm_test_chan);
    TEST_ASSERT_FATAL(rc == 0);
    ble_br_test_util_rx_num_completed_pkts(2, 1);
    ble_br_test_util_l2cap_rx_conn_rsp(&chan, 2, BLE_BR_L2CAP_ERTM_TEST_PSM, 0x0050);
    ble_br_test_util_rx_num_completed_pkts(2, 1);
    ble_br_test_util_ertm_config(&ertm, &chan, &ble_br_l2cap_ertm_test_cfg, 0);
    TEST_ASSERT(ble_br_l2cap_ertm_test_connected_cnt == 1);
    ble_br_test_util_rx_num_completed_pkts(2, 2);

    /* Two I-frames of 108 bytes, two packets each: one goes. */
    rc = ble_br_l2cap_ertm_test_util_send(data, 100);
    TEST_ASSERT(rc == 0);
    rc = ble_br_l2cap_ertm_test_util_send(data, 100);
    TEST_ASSERT(rc == 0);
    TEST_ASSERT(ble_hs_test_util_prev_tx_queue_sz() == 2);
    ble_br_l2cap_ertm_test_util_verify_tx_iframe(&ertm, 0, 0, 0, data, 100);

    /* The other one goes as the controller takes more. */
    ble_br_test_util_rx_num_completed_pkts(2, 2);
    TEST_ASSERT(ble_hs_test_util_prev_tx_queue_sz() == 2);
    ble_br_l2cap_ertm_test_util_verify_tx_iframe(&ertm, 1, 0, 0, data, 100);
    ble_br_test_util_rx_num_completed_pkts(2, 2);

    ble_br_test_util_ertm_rx_sframe(&ertm, BLE_BR_L2CAP_ERTM_TEST_RR, 2, 0, 0);

    rc = ble_br_l2cap_disconnect(ble_br_l2cap_ertm_test_chan);
    TEST_ASSERT(rc == 0);
    ble_br_test_util_l2cap_verify_tx_disconnect(&ertm.chan);

    ble_br_test_util_verify_tx_none();
    ble_hs_test_util_assert_mbufs_freed(NULL);
}

#endif

TEST_SUITE(ble_br_l2cap_ertm_test_suite)
{
#if MYNEWT_VAL(BLE_BREDR_L2CAP_ERTM)
    ble_br_l2cap_ertm_test_fcs();
    ble_br_l2cap_ertm_test_config();
    ble_br_l2cap_ertm_test_config_incoming();
    ble_br_l2cap_ertm_test_config_fallback();
    ble_br_l2cap_ertm_test_config_no_feature();
    ble_br_l2cap_ertm_test_config_mandatory();
    ble_br_l2cap_ertm_test_config_fcs();
    ble_br_l2cap_ertm_test_config_unknown_opts();
    ble_br_l2cap_ertm_test_reconfig();
    ble_br_l2cap_ertm_test_tx_window();
    ble_br_l2cap_ertm_test_tx_timeout();
    ble_br_l2cap_ertm_test_tx_rej();
    ble_br_l2cap_ertm_test_tx_srej();
    ble_br_l2cap_ertm_test_tx_max_transmit();
    ble_br_l2cap_ertm_test_tx_sar();
    ble_br_l2cap_ertm_test_rx_seq();
    ble_br_l2cap_ertm_test_rx_rnr_poll();
    ble_br_l2cap_ertm_test_rx_sar();
    ble_br_l2cap_ertm_test_rx_invalid();
    ble_br_l2cap_ertm_test_teardown();
    ble_br_l2cap_ertm_test_acl_credits();
#endif
}
