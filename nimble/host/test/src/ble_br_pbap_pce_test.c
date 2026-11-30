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
#include "host/ble_br_hfp_hf.h"
#include "host/ble_br_pbap_pce.h"
#include "ble_hs_test.h"
#include "ble_hs_test_util.h"
#include "ble_br_test_util.h"

#if MYNEWT_VAL(BLE_BREDR_PBAP_PCE)

#define BLE_BR_PBAP_PCE_TEST_EVENT_MAX 32
#define BLE_BR_PBAP_PCE_TEST_DATA_MAX  512
#define BLE_BR_PBAP_PCE_TEST_PKT_MAX   256

/* Where the service of the peer is, and the link to it. */
#define BLE_BR_PBAP_PCE_TEST_CHANNEL 5
#define BLE_BR_PBAP_PCE_TEST_DLCI    (BLE_BR_PBAP_PCE_TEST_CHANNEL << 1)

/* How long the server takes to answer at most. */
#define BLE_BR_PBAP_PCE_TEST_CONNECT_TIMEOUT_MS 30000
#define BLE_BR_PBAP_PCE_TEST_RSP_TIMEOUT_MS     20000

#define BLE_BR_PBAP_PCE_TEST_RSP_CONTINUE     0x90
#define BLE_BR_PBAP_PCE_TEST_RSP_SUCCESS      0xa0
#define BLE_BR_PBAP_PCE_TEST_RSP_UNAUTHORIZED 0xc1
#define BLE_BR_PBAP_PCE_TEST_RSP_FORBIDDEN    0xc3
#define BLE_BR_PBAP_PCE_TEST_RSP_NOT_FOUND    0xc4
#define BLE_BR_PBAP_PCE_TEST_RSP_UNAVAILABLE  0xd3

static const uint8_t ble_br_pbap_pce_test_addr[BLE_DEV_ADDR_LEN] = {
    0x01, 0x02, 0x03, 0x04, 0x05, 0x06,
};

/* CONNECT: version 1.0, packets of up to 512 bytes, and the target of the
 * profile, 796135f0-f0c5-11d8-0966-0800200c9a66.
 */
static const uint8_t ble_br_pbap_pce_test_connect_req[] = {
    0x80, 0x00, 0x1a, 0x10, 0x00, 0x02, 0x00, 0x46, 0x00,
    0x13, 0x79, 0x61, 0x35, 0xf0, 0xf0, 0xc5, 0x11, 0xd8,
    0x09, 0x66, 0x08, 0x00, 0x20, 0x0c, 0x9a, 0x66,
};

/* The same, with the features of the client: download and browsing. */
static const uint8_t ble_br_pbap_pce_test_connect_req_features[] = {
    0x80, 0x00, 0x23, 0x10, 0x00, 0x02, 0x00, 0x46, 0x00, 0x13, 0x79, 0x61,
    0x35, 0xf0, 0xf0, 0xc5, 0x11, 0xd8, 0x09, 0x66, 0x08, 0x00, 0x20, 0x0c,
    0x9a, 0x66, 0x4c, 0x00, 0x09, 0x10, 0x04, 0x00, 0x00, 0x00, 0x03,
};

/* Success: packets of up to 1024 bytes, connection 1, and who answers. */
static const uint8_t ble_br_pbap_pce_test_connect_rsp[] = {
    0xa0, 0x00, 0x1f, 0x10, 0x00, 0x04, 0x00, 0xcb, 0x00, 0x00, 0x00,
    0x01, 0x4a, 0x00, 0x13, 0x79, 0x61, 0x35, 0xf0, 0xf0, 0xc5, 0x11,
    0xd8, 0x09, 0x66, 0x08, 0x00, 0x20, 0x0c, 0x9a, 0x66,
};

/* GET for the next part of an object, ABORT and DISCONNECT, on connection 1. */
static const uint8_t ble_br_pbap_pce_test_get_next_req[] = {
    0x83, 0x00, 0x08, 0xcb, 0x00, 0x00, 0x00, 0x01,
};
static const uint8_t ble_br_pbap_pce_test_abort_req[] = {
    0xff, 0x00, 0x08, 0xcb, 0x00, 0x00, 0x00, 0x01,
};
static const uint8_t ble_br_pbap_pce_test_disconnect_req[] = {
    0x81, 0x00, 0x08, 0xcb, 0x00, 0x00, 0x00, 0x01,
};

/* All the entries of a list: no more than 65535 of them, from the first. */
static const uint8_t ble_br_pbap_pce_test_params_all[] = {
    0x01, 0x01, 0x00, 0x04, 0x02, 0xff, 0xff, 0x05, 0x02, 0x00, 0x00,
};

struct ble_br_pbap_pce_test_event {
    struct ble_br_pbap_pce_event event;
    /* Where the piece of a data event is kept. */
    uint16_t data_off;
};

static struct ble_br_pbap_pce_test_event ble_br_pbap_pce_test_events[BLE_BR_PBAP_PCE_TEST_EVENT_MAX];
static int ble_br_pbap_pce_test_event_head;
static int ble_br_pbap_pce_test_event_tail;
static uint8_t ble_br_pbap_pce_test_data[BLE_BR_PBAP_PCE_TEST_DATA_MAX];
static uint16_t ble_br_pbap_pce_test_data_len;
/* What the application does when it gets a piece of an object. */
static int ble_br_pbap_pce_test_data_abort;
static int ble_br_pbap_pce_test_data_disconnect;
static int ble_br_pbap_pce_test_cb_arg;

/* What the application does from its callback the next time it gets an
 * event of each type, and what it got for it.
 */
#define BLE_BR_PBAP_PCE_TEST_ACT_NONE       0
#define BLE_BR_PBAP_PCE_TEST_ACT_CONNECT    1
#define BLE_BR_PBAP_PCE_TEST_ACT_DISCONNECT 2
#define BLE_BR_PBAP_PCE_TEST_ACT_PULL       3
#define BLE_BR_PBAP_PCE_TEST_ACT_ABORT      4
#define BLE_BR_PBAP_PCE_TEST_ACT_NEXT       5

static uint8_t ble_br_pbap_pce_test_act[4];
static int ble_br_pbap_pce_test_act_rc[4];

/* The connection of the server the peer is: 2, unless a test selects a
 * second one.
 */
static uint16_t ble_br_pbap_pce_test_conn_handle;

static struct ble_br_test_util_chan ble_br_pbap_pce_test_chan;
static struct ble_br_test_util_link ble_br_pbap_pce_test_link;

/* The link of the server that is not selected. */
static struct ble_br_test_util_chan ble_br_pbap_pce_test_other_chan;
static struct ble_br_test_util_link ble_br_pbap_pce_test_other_link;
static uint16_t ble_br_pbap_pce_test_sdp_tid;

static void ble_br_pbap_pce_test_cb_data(struct ble_br_pbap_pce_test_event *entry);
static void ble_br_pbap_pce_test_cb_act(const struct ble_br_pbap_pce_event *event);

static void
ble_br_pbap_pce_test_cb(const struct ble_br_pbap_pce_event *event, void *arg)
{
    struct ble_br_pbap_pce_test_event *entry;

    TEST_ASSERT(arg == &ble_br_pbap_pce_test_cb_arg);
    TEST_ASSERT_FATAL(ble_br_pbap_pce_test_event_tail < BLE_BR_PBAP_PCE_TEST_EVENT_MAX);

    entry = &ble_br_pbap_pce_test_events[ble_br_pbap_pce_test_event_tail++];
    entry->event = *event;

    if (event->type == BLE_BR_PBAP_PCE_EVENT_DATA) {
        ble_br_pbap_pce_test_cb_data(entry);
    }

    ble_br_pbap_pce_test_cb_act(event);
}

static void
ble_br_pbap_pce_test_cb_act(const struct ble_br_pbap_pce_event *event)
{
    uint8_t act;
    int rc;

    TEST_ASSERT_FATAL(event->type < 4);
    act = ble_br_pbap_pce_test_act[event->type];
    ble_br_pbap_pce_test_act[event->type] = BLE_BR_PBAP_PCE_TEST_ACT_NONE;

    switch (act) {
    case BLE_BR_PBAP_PCE_TEST_ACT_CONNECT:
        rc = ble_br_pbap_pce_connect(event->conn_handle);
        break;
    case BLE_BR_PBAP_PCE_TEST_ACT_DISCONNECT:
        rc = ble_br_pbap_pce_disconnect(event->conn_handle);
        break;
    case BLE_BR_PBAP_PCE_TEST_ACT_PULL:
        rc = ble_br_pbap_pce_pull_vcard_listing(event->conn_handle, "", NULL);
        break;
    case BLE_BR_PBAP_PCE_TEST_ACT_ABORT:
        rc = ble_br_pbap_pce_abort(event->conn_handle);
        break;
    case BLE_BR_PBAP_PCE_TEST_ACT_NEXT:
        rc = ble_br_pbap_pce_next(event->conn_handle);
        break;
    default:
        return;
    }

    ble_br_pbap_pce_test_act_rc[event->type] = rc;
}

static void
ble_br_pbap_pce_test_cb_data(struct ble_br_pbap_pce_test_event *entry)
{
    const struct ble_br_pbap_pce_event *event = &entry->event;
    int rc;

    TEST_ASSERT_FATAL(ble_br_pbap_pce_test_data_len + event->data.len <=
                      sizeof ble_br_pbap_pce_test_data);
    entry->data_off = ble_br_pbap_pce_test_data_len;
    memcpy(ble_br_pbap_pce_test_data + ble_br_pbap_pce_test_data_len,
           event->data.data, event->data.len);
    ble_br_pbap_pce_test_data_len += event->data.len;

    if (ble_br_pbap_pce_test_data_abort) {
        ble_br_pbap_pce_test_data_abort = 0;
        rc = ble_br_pbap_pce_abort(event->conn_handle);
        TEST_ASSERT(rc == 0);
    }
    if (ble_br_pbap_pce_test_data_disconnect) {
        ble_br_pbap_pce_test_data_disconnect = 0;
        rc = ble_br_pbap_pce_disconnect(event->conn_handle);
        TEST_ASSERT(rc == 0);
    }
}

/**
 * Retrieves the oldest event the application has not looked at yet; all of
 * them are expected to be for the connection of the server that is
 * selected.
 */
static const struct ble_br_pbap_pce_test_event *
ble_br_pbap_pce_test_util_event_next(void)
{
    const struct ble_br_pbap_pce_test_event *entry;

    TEST_ASSERT_FATAL(ble_br_pbap_pce_test_event_head < ble_br_pbap_pce_test_event_tail);

    entry = &ble_br_pbap_pce_test_events[ble_br_pbap_pce_test_event_head++];
    TEST_ASSERT(entry->event.conn_handle == ble_br_pbap_pce_test_conn_handle);

    return entry;
}

static void
ble_br_pbap_pce_test_util_verify_no_event(void)
{
    TEST_ASSERT(ble_br_pbap_pce_test_event_head == ble_br_pbap_pce_test_event_tail);
}

static void
ble_br_pbap_pce_test_util_verify_connect(int status)
{
    const struct ble_br_pbap_pce_test_event *entry;

    entry = ble_br_pbap_pce_test_util_event_next();
    TEST_ASSERT(entry->event.type == BLE_BR_PBAP_PCE_EVENT_CONNECT);
    TEST_ASSERT(entry->event.connect.status == status);
    TEST_ASSERT(entry->event.connect.transport == BLE_BR_PBAP_PCE_TRANSPORT_RFCOMM);
}

static void
ble_br_pbap_pce_test_util_verify_disconnect(void)
{
    const struct ble_br_pbap_pce_test_event *entry;

    entry = ble_br_pbap_pce_test_util_event_next();
    TEST_ASSERT(entry->event.type == BLE_BR_PBAP_PCE_EVENT_DISCONNECT);
}

/**
 * Verifies the connection ended, and why: 0 if the application ended it.
 */
static void
ble_br_pbap_pce_test_util_verify_disconnect_reason(int reason)
{
    const struct ble_br_pbap_pce_test_event *entry;

    entry = ble_br_pbap_pce_test_util_event_next();
    TEST_ASSERT(entry->event.type == BLE_BR_PBAP_PCE_EVENT_DISCONNECT);
    TEST_ASSERT(entry->event.disconnect.reason == reason);
}

static void
ble_br_pbap_pce_test_util_verify_data(const char *str)
{
    const struct ble_br_pbap_pce_test_event *entry;

    entry = ble_br_pbap_pce_test_util_event_next();
    TEST_ASSERT_FATAL(entry->event.type == BLE_BR_PBAP_PCE_EVENT_DATA);
    TEST_ASSERT_FATAL(entry->event.data.len == strlen(str));
    TEST_ASSERT(memcmp(ble_br_pbap_pce_test_data + entry->data_off, str,
                       strlen(str)) == 0);
}

/**
 * Verifies an operation ended, and what the server told of its object.
 *
 * @param flags                 Which of the values that follow the server
 *                                  gave.
 */
static void
ble_br_pbap_pce_test_util_verify_complete_values(int status, uint8_t flags,
                                                 uint16_t phonebook_size,
                                                 uint8_t new_missed_calls)
{
    const struct ble_br_pbap_pce_test_event *entry;

    entry = ble_br_pbap_pce_test_util_event_next();
    TEST_ASSERT_FATAL(entry->event.type == BLE_BR_PBAP_PCE_EVENT_COMPLETE);
    TEST_ASSERT(entry->event.complete.status == status);
    TEST_ASSERT(entry->event.complete.flags == flags);
    TEST_ASSERT(entry->event.complete.phonebook_size == phonebook_size);
    TEST_ASSERT(entry->event.complete.new_missed_calls == new_missed_calls);
}

static void
ble_br_pbap_pce_test_util_verify_complete(int status)
{
    ble_br_pbap_pce_test_util_verify_complete_values(status, 0, 0, 0);
}

/**
 * Starts the host and the profile, with a connection to the peer.
 */
static void
ble_br_pbap_pce_test_util_init(int encrypted)
{
    int rc;

    /* The packets below are made for these sizes. */
    TEST_ASSERT_FATAL(MYNEWT_VAL(BLE_BREDR_OBEX_MAX_PKT_LEN) == 512);
    TEST_ASSERT_FATAL(MYNEWT_VAL(BLE_BREDR_RFCOMM_MTU) == 127);

    ble_br_test_util_init();

    ble_br_pbap_pce_test_conn_handle = 2;
    ble_br_pbap_pce_test_event_head = 0;
    ble_br_pbap_pce_test_event_tail = 0;
    ble_br_pbap_pce_test_data_len = 0;
    ble_br_pbap_pce_test_data_abort = 0;
    ble_br_pbap_pce_test_data_disconnect = 0;
    ble_br_pbap_pce_test_sdp_tid = 0;
    memset(ble_br_pbap_pce_test_act, 0, sizeof ble_br_pbap_pce_test_act);
    memset(ble_br_pbap_pce_test_act_rc, 0xff, sizeof ble_br_pbap_pce_test_act_rc);

    rc = ble_br_pbap_pce_init(ble_br_pbap_pce_test_cb, &ble_br_pbap_pce_test_cb_arg);
    TEST_ASSERT_FATAL(rc == 0);

    ble_br_test_util_create_conn(2, ble_br_pbap_pce_test_addr, encrypted);
}

/**
 * Has the server of the peer tell what is known of its phone book service.
 *
 * @param channel               The RFCOMM channel; 0 if it has none.
 * @param psm                   The L2CAP PSM; 0 if it has none.
 * @param has_features          Whether it tells its features, which are
 *                                  all there are.
 */
static void
ble_br_pbap_pce_test_util_sdp_service(uint8_t channel, uint16_t psm, int has_features)
{
    /* A search for the phone book server service: its protocols, its
     * profile, its L2CAP PSM and its features.
     */
    uint8_t exp_req[] = {
        0x06, 0x00, 0x01, 0x00, 0x16, 0x35, 0x03, 0x19, 0x11,
        0x2f, 0x00, 0xa0, 0x35, 0x0c, 0x09, 0x00, 0x04, 0x09,
        0x00, 0x09, 0x09, 0x02, 0x00, 0x09, 0x03, 0x17, 0x00,
    };
    /* L2CAP, RFCOMM with its server channel, which is filled in, and OBEX. */
    static const uint8_t protocols[] = {
        0x09, 0x00, 0x04, 0x35, 0x11, 0x35, 0x03, 0x19, 0x01, 0x00, 0x35,
        0x05, 0x19, 0x00, 0x03, 0x08, 0x00, 0x35, 0x03, 0x19, 0x00, 0x08,
    };
    uint8_t rsp[5 + 2 + 4 + sizeof protocols + 6 + 8 + 1];
    struct ble_br_test_util_chan chan;
    uint8_t *record;
    uint8_t *p;

    /* The attribute lists, with the list of the record if it has one. */
    record = rsp + 5 + 2 + 4;
    p = record;
    if (channel != 0) {
        memcpy(p, protocols, sizeof protocols);
        p[16] = channel;
        p += sizeof protocols;
    }
    if (psm != 0) {
        p[0] = 0x09;
        put_be16(p + 1, 0x0200);
        p[3] = 0x09;
        put_be16(p + 4, psm);
        p += 6;
    }
    if (has_features) {
        p[0] = 0x09;
        put_be16(p + 1, 0x0317);
        p[3] = 0x0a;
        put_be32(p + 4, 0x000003ff);
        p += 8;
    }

    if (p == record) {
        p = rsp + 5 + 2;
        *p++ = 0x35;
        *p++ = 0;
    } else {
        rsp[7] = 0x35;
        rsp[8] = 2 + (p - record);
        rsp[9] = 0x35;
        rsp[10] = p - record;
    }
    put_be16(rsp + 5, p - (rsp + 7));
    *p++ = 0;

    /* Each request of the client has a transaction ID of its own. */
    ble_br_pbap_pce_test_sdp_tid++;
    put_be16(exp_req + 1, ble_br_pbap_pce_test_sdp_tid);
    rsp[0] = 0x07;
    put_be16(rsp + 1, ble_br_pbap_pce_test_sdp_tid);
    put_be16(rsp + 3, p - (rsp + 5));

    ble_br_test_util_l2cap_rx_connect_rsp(&chan, ble_br_pbap_pce_test_conn_handle,
                                          BLE_BR_L2CAP_PSM_SDP, 0x0070);
    ble_br_test_util_verify_tx_l2cap(ble_br_pbap_pce_test_conn_handle,
                                     chan.peer_cid, exp_req, sizeof exp_req);

    ble_br_test_util_rx_l2cap(ble_br_pbap_pce_test_conn_handle, chan.our_cid,
                              rsp, p - rsp);

    ble_br_test_util_l2cap_verify_tx_disconnect(&chan);
}

/**
 * Has the server of the peer tell where its phone book service is.
 *
 * @param channel               The RFCOMM channel; 0 for no such service.
 */
static void
ble_br_pbap_pce_test_util_sdp(uint8_t channel)
{
    ble_br_pbap_pce_test_util_sdp_service(channel, 0, 0);
}

static void
ble_br_pbap_pce_test_util_rx(const void *data, uint16_t len)
{
    ble_br_test_util_rfcomm_link_rx(&ble_br_pbap_pce_test_link, data, len);
}

static void
ble_br_pbap_pce_test_util_verify_tx(const void *data, uint16_t len)
{
    ble_br_test_util_rfcomm_link_verify_tx(&ble_br_pbap_pce_test_link, data, len);
}

/**
 * Receives a response of the server.
 *
 * @param hdrs                  The headers of the response.
 */
static void
ble_br_pbap_pce_test_util_rx_rsp(uint8_t code, const void *hdrs, uint16_t hdrs_len)
{
    uint8_t pkt[BLE_BR_PBAP_PCE_TEST_PKT_MAX];

    TEST_ASSERT_FATAL(3 + hdrs_len <= (int)sizeof pkt);

    pkt[0] = code;
    put_be16(pkt + 1, 3 + hdrs_len);
    if (hdrs_len > 0) {
        memcpy(pkt + 3, hdrs, hdrs_len);
    }

    ble_br_pbap_pce_test_util_rx(pkt, 3 + hdrs_len);
}

/**
 * Receives a response that carries a piece of an object.
 *
 * @param code                  The response code: the piece is the last one
 *                                  if it is success.
 */
static void
ble_br_pbap_pce_test_util_rx_body(uint8_t code, const char *str)
{
    uint8_t hdr[BLE_BR_PBAP_PCE_TEST_PKT_MAX - 3];
    uint16_t len;

    len = strlen(str);
    TEST_ASSERT_FATAL(3 + len <= (int)sizeof hdr);

    hdr[0] = code == BLE_BR_PBAP_PCE_TEST_RSP_SUCCESS ? 0x49 : 0x48;
    put_be16(hdr + 1, 3 + len);
    memcpy(hdr + 3, str, len);

    ble_br_pbap_pce_test_util_rx_rsp(code, hdr, 3 + len);
}

/**
 * Appends a header with a name to a packet.
 *
 * @return                      The length of the packet with the header.
 */
static uint16_t
ble_br_pbap_pce_test_util_put_name(uint8_t *pkt, uint16_t off, const char *name)
{
    uint16_t len;
    uint16_t i;

    len = strlen(name);

    pkt[off] = 0x01;
    if (len == 0) {
        put_be16(pkt + off + 1, 3);
        return off + 3;
    }

    /* The text takes two bytes for each character and for its end. */
    put_be16(pkt + off + 1, 3 + 2 * (len + 1));
    off += 3;
    for (i = 0; i <= len; i++) {
        pkt[off++] = 0x00;
        pkt[off++] = name[i];
    }

    return off;
}

/**
 * Verifies the host asked the server to go to a folder below the current
 * one, which is not to be created; to the root folder if it has no name.
 */
static void
ble_br_pbap_pce_test_util_verify_tx_setpath(const char *folder)
{
    uint8_t pkt[BLE_BR_PBAP_PCE_TEST_PKT_MAX] = {
        0x85, 0x00, 0x00, 0x02, 0x00, 0xcb, 0x00, 0x00, 0x00, 0x01,
    };
    uint16_t len;

    len = ble_br_pbap_pce_test_util_put_name(pkt, 10, folder);
    put_be16(pkt + 1, len);

    ble_br_pbap_pce_test_util_verify_tx(pkt, len);
    ble_br_test_util_verify_tx_none();
}

/**
 * Makes the request for an object: connection 1, the single response mode
 * if asked for, then the name, the type with its terminator and the
 * application parameters.
 *
 * @return                      The length of the request.
 */
static uint16_t
ble_br_pbap_pce_test_util_make_get(uint8_t *pkt, int srm, const char *name,
                                   const char *type, const uint8_t *params,
                                   uint8_t params_len)
{
    static const uint8_t hdr[] = {
        0x83, 0x00, 0x00, 0xcb, 0x00, 0x00, 0x00, 0x01, 0x97, 0x01,
    };
    uint16_t len;

    memcpy(pkt, hdr, sizeof hdr);
    len = ble_br_pbap_pce_test_util_put_name(pkt, srm ? 10 : 8, name);

    pkt[len] = 0x42;
    put_be16(pkt + len + 1, 3 + strlen(type) + 1);
    strcpy((char *)pkt + len + 3, type);
    len += 3 + strlen(type) + 1;

    pkt[len] = 0x4c;
    put_be16(pkt + len + 1, 3 + params_len);
    memcpy(pkt + len + 3, params, params_len);
    len += 3 + params_len;

    put_be16(pkt + 1, len);

    return len;
}

/**
 * Verifies the host asked for an object.
 */
static void
ble_br_pbap_pce_test_util_verify_tx_get(const char *name, const char *type,
                                        const uint8_t *params, uint8_t params_len)
{
    uint8_t pkt[BLE_BR_PBAP_PCE_TEST_PKT_MAX];
    uint16_t len;

    len = ble_br_pbap_pce_test_util_make_get(pkt, 0, name, type, params, params_len);

    ble_br_pbap_pce_test_util_verify_tx(pkt, len);
    ble_br_test_util_verify_tx_none();
}

/**
 * Has the host ask for the listing of a folder the server is in already,
 * with all its entries.
 */
static void
ble_br_pbap_pce_test_util_pull_listing(const char *folder)
{
    int rc;

    rc = ble_br_pbap_pce_pull_vcard_listing(ble_br_pbap_pce_test_conn_handle,
                                            folder, NULL);
    TEST_ASSERT_FATAL(rc == 0);
    ble_br_pbap_pce_test_util_verify_tx_get("", "x-bt/vcard-listing",
                                            ble_br_pbap_pce_test_params_all,
                                            sizeof ble_br_pbap_pce_test_params_all);
    ble_br_pbap_pce_test_util_verify_no_event();
}

/**
 * Has the host find the service of the peer and open a link to it, on
 * which it asks for a session.
 */
static void
ble_br_pbap_pce_test_util_open(void)
{
    ble_br_pbap_pce_test_link.chan = &ble_br_pbap_pce_test_chan;
    ble_br_pbap_pce_test_link.dlci = BLE_BR_PBAP_PCE_TEST_DLCI;
    ble_br_pbap_pce_test_link.cr = 1;
    ble_br_pbap_pce_test_link.rx_cnt = 0;

    ble_br_pbap_pce_test_util_sdp(BLE_BR_PBAP_PCE_TEST_CHANNEL);

    ble_br_test_util_rfcomm_rx_accept(&ble_br_pbap_pce_test_chan,
                                      ble_br_pbap_pce_test_conn_handle,
                                      BLE_BR_PBAP_PCE_TEST_DLCI, 7);
    ble_br_test_util_rfcomm_link_rx_credits(&ble_br_pbap_pce_test_link, 100);

    ble_br_pbap_pce_test_util_verify_tx(ble_br_pbap_pce_test_connect_req,
                                        sizeof ble_br_pbap_pce_test_connect_req);
    ble_br_test_util_verify_tx_none();
    ble_br_pbap_pce_test_util_verify_no_event();
}

/**
 * Has the host connect to the server of the peer, on an encrypted
 * connection.
 */
static void
ble_br_pbap_pce_test_util_connect(void)
{
    int rc;

    rc = ble_br_pbap_pce_connect(ble_br_pbap_pce_test_conn_handle);
    TEST_ASSERT_FATAL(rc == 0);
    TEST_ASSERT(ble_hs_test_util_hci_out_first() == NULL);

    ble_br_pbap_pce_test_util_open();

    ble_br_pbap_pce_test_util_rx(ble_br_pbap_pce_test_connect_rsp,
                                 sizeof ble_br_pbap_pce_test_connect_rsp);
    ble_br_pbap_pce_test_util_verify_connect(0);
    ble_br_pbap_pce_test_util_verify_no_event();
    ble_br_test_util_verify_tx_none();
}

static void
ble_br_pbap_pce_test_util_init_connected(void)
{
    ble_br_pbap_pce_test_util_init(1);
    ble_br_pbap_pce_test_util_connect();
}

/**
 * Starts the host with a connection to the server, which is in the
 * specified folder, one below the root.
 */
static void
ble_br_pbap_pce_test_util_init_folder(const char *folder)
{
    int rc;

    ble_br_pbap_pce_test_util_init_connected();

    rc = ble_br_pbap_pce_pull_vcard_listing(2, folder, NULL);
    TEST_ASSERT_FATAL(rc == 0);
    ble_br_pbap_pce_test_util_verify_tx_setpath("");
    ble_br_pbap_pce_test_util_rx_rsp(BLE_BR_PBAP_PCE_TEST_RSP_SUCCESS, NULL, 0);
    ble_br_pbap_pce_test_util_verify_tx_setpath(folder);
    ble_br_pbap_pce_test_util_rx_rsp(BLE_BR_PBAP_PCE_TEST_RSP_SUCCESS, NULL, 0);
    ble_br_pbap_pce_test_util_verify_tx_get("", "x-bt/vcard-listing",
                                            ble_br_pbap_pce_test_params_all,
                                            sizeof ble_br_pbap_pce_test_params_all);
    ble_br_pbap_pce_test_util_rx_body(BLE_BR_PBAP_PCE_TEST_RSP_SUCCESS, "x");
    ble_br_pbap_pce_test_util_verify_data("x");
    ble_br_pbap_pce_test_util_verify_complete(0);
    ble_br_pbap_pce_test_util_verify_no_event();
}

/**
 * Verifies the host closed the link to the server, and the session with
 * it.
 */
static void
ble_br_pbap_pce_test_util_verify_tx_close(void)
{
    ble_br_test_util_rfcomm_link_verify_tx_close(&ble_br_pbap_pce_test_link);
}

/**
 * Verifies nothing of the profile is left to time out.
 */
static void
ble_br_pbap_pce_test_util_verify_no_timer(void)
{
    TEST_ASSERT(ble_br_test_util_time_advance(ble_npl_time_ms_to_ticks32(
                    BLE_BR_PBAP_PCE_TEST_CONNECT_TIMEOUT_MS)) == BLE_HS_FOREVER);
    ble_br_pbap_pce_test_util_verify_no_event();
}

/**
 * Has the other server be the peer from now on.
 */
static void
ble_br_pbap_pce_test_util_select(uint16_t conn_handle)
{
    struct ble_br_test_util_chan chan = ble_br_pbap_pce_test_chan;
    struct ble_br_test_util_link link = ble_br_pbap_pce_test_link;

    TEST_ASSERT_FATAL(conn_handle != ble_br_pbap_pce_test_conn_handle);

    ble_br_pbap_pce_test_chan = ble_br_pbap_pce_test_other_chan;
    ble_br_pbap_pce_test_link = ble_br_pbap_pce_test_other_link;
    ble_br_pbap_pce_test_other_chan = chan;
    ble_br_pbap_pce_test_other_link = link;

    ble_br_pbap_pce_test_conn_handle = conn_handle;
}

TEST_CASE_SELF(ble_br_pbap_pce_test_two_servers)
{
    static const uint8_t other_addr[BLE_DEV_ADDR_LEN] = {
        0x11, 0x12, 0x13, 0x14, 0x15, 0x16,
    };
    int rc;

    ble_br_pbap_pce_test_util_init_connected();
    ble_br_test_util_create_conn(3, other_addr, 1);

    /*** Each server gets a connection of its own. */
    rc = ble_br_pbap_pce_pull_vcard_listing(3, "", NULL);
    TEST_ASSERT(rc == BLE_HS_ENOTCONN);

    ble_br_pbap_pce_test_util_select(3);
    ble_br_pbap_pce_test_util_connect();

    rc = ble_br_pbap_pce_connect(2);
    TEST_ASSERT(rc == BLE_HS_EALREADY);
    rc = ble_br_pbap_pce_connect(3);
    TEST_ASSERT(rc == BLE_HS_EALREADY);

    /*** One operation runs at a time with each server. */
    ble_br_pbap_pce_test_util_pull_listing("");

    ble_br_pbap_pce_test_util_select(2);
    ble_br_pbap_pce_test_util_pull_listing("");

    rc = ble_br_pbap_pce_pull_vcard_listing(2, "", NULL);
    TEST_ASSERT(rc == BLE_HS_EBUSY);
    rc = ble_br_pbap_pce_pull_vcard_listing(3, "", NULL);
    TEST_ASSERT(rc == BLE_HS_EBUSY);

    ble_br_pbap_pce_test_util_rx_body(BLE_BR_PBAP_PCE_TEST_RSP_SUCCESS, "two");
    ble_br_pbap_pce_test_util_verify_data("two");
    ble_br_pbap_pce_test_util_verify_complete(0);
    ble_br_pbap_pce_test_util_verify_no_event();

    ble_br_pbap_pce_test_util_select(3);
    ble_br_pbap_pce_test_util_rx_body(BLE_BR_PBAP_PCE_TEST_RSP_SUCCESS, "three");
    ble_br_pbap_pce_test_util_verify_data("three");
    ble_br_pbap_pce_test_util_verify_complete(0);
    ble_br_pbap_pce_test_util_verify_no_event();

    /*** A server that goes leaves the other one as it is. */
    ble_br_pbap_pce_test_util_pull_listing("");

    ble_hs_test_util_hci_rx_disconn_complete_event(3, 0, BLE_ERR_CONN_SPVN_TMO);
    ble_br_test_util_gap_event_next();
    ble_br_test_util_tx_queue_clear();

    ble_br_pbap_pce_test_util_verify_complete(BLE_HS_ENOTCONN);
    ble_br_pbap_pce_test_util_verify_disconnect();
    ble_br_pbap_pce_test_util_verify_no_event();

    rc = ble_br_pbap_pce_pull_vcard_listing(3, "", NULL);
    TEST_ASSERT(rc == BLE_HS_ENOTCONN);

    ble_br_pbap_pce_test_util_select(2);
    ble_br_pbap_pce_test_util_pull_listing("");
    ble_br_pbap_pce_test_util_rx_body(BLE_BR_PBAP_PCE_TEST_RSP_SUCCESS, "again");
    ble_br_pbap_pce_test_util_verify_data("again");
    ble_br_pbap_pce_test_util_verify_complete(0);
    ble_br_pbap_pce_test_util_verify_no_event();

    /*** The server that is back takes the connection that is free. */
    ble_br_test_util_create_conn(3, other_addr, 1);
    ble_br_pbap_pce_test_util_select(3);
    ble_br_pbap_pce_test_util_connect();

    ble_br_test_util_verify_tx_none();
    ble_hs_test_util_assert_mbufs_freed(NULL);
}

TEST_CASE_SELF(ble_br_pbap_pce_test_sdp_record)
{
    static const uint8_t pattern[] = { 0x35, 0x03, 0x19, 0x11, 0x2e };
    static const uint8_t pattern_pse[] = { 0x35, 0x03, 0x19, 0x11, 0x2f };
    static const uint8_t ids_all[] = { 0x35, 0x05, 0x0a, 0x00, 0x00, 0xff, 0xff };
    /* The record of the client: record handle, service class (phone book
     * client), browse group (the public root), profile (Phone Book Access
     * 1.2 if it takes OBEX over L2CAP, else 1.1) and service name.
     */
    static const uint8_t lists[] = {
        0x35, 0x34, 0x35, 0x32, 0x09, 0x00, 0x00, 0x0a, 0x00, 0x01,
        0x00, 0x00, 0x09, 0x00, 0x01, 0x35, 0x03, 0x19, 0x11, 0x2e,
        0x09, 0x00, 0x05, 0x35, 0x03, 0x19, 0x10, 0x02, 0x09, 0x00,
        0x09, 0x35, 0x08, 0x35, 0x06, 0x19, 0x11, 0x30, 0x09, 0x01,
#if MYNEWT_VAL(BLE_BREDR_L2CAP_ERTM)
        0x02,
#else
        0x01,
#endif
        0x09, 0x01, 0x00, 0x25, 0x08, 'P',  'B',  'A',  'P',  ' ',
        'P',  'C',  'E',
    };
    static const uint8_t lists_none[] = { 0x35, 0x00 };
    struct ble_br_test_util_chan chan;
    uint8_t req[5 + sizeof pattern + 2 + sizeof ids_all + 1];
    uint8_t rsp[5 + 2 + sizeof lists + 1];

    ble_br_pbap_pce_test_util_init(1);

    ble_br_test_util_l2cap_rx_connect(&chan, 2, BLE_BR_L2CAP_PSM_SDP, 0x0050);

    /*** A search for all the attributes of the client service. */
    req[0] = 0x06;
    put_be16(req + 1, 1);
    put_be16(req + 3, sizeof req - 5);
    memcpy(req + 5, pattern, sizeof pattern);
    put_be16(req + 5 + sizeof pattern, 0xffff);
    memcpy(req + 5 + sizeof pattern + 2, ids_all, sizeof ids_all);
    req[sizeof req - 1] = 0;
    ble_br_test_util_rx_l2cap(2, chan.our_cid, req, sizeof req);

    rsp[0] = 0x07;
    put_be16(rsp + 1, 1);
    put_be16(rsp + 3, sizeof rsp - 5);
    put_be16(rsp + 5, sizeof lists);
    memcpy(rsp + 7, lists, sizeof lists);
    rsp[sizeof rsp - 1] = 0;
    ble_br_test_util_verify_tx_l2cap(2, chan.peer_cid, rsp, sizeof rsp);

    /*** The host is no server. */
    put_be16(req + 1, 2);
    memcpy(req + 5, pattern_pse, sizeof pattern_pse);
    ble_br_test_util_rx_l2cap(2, chan.our_cid, req, sizeof req);

    put_be16(rsp + 1, 2);
    put_be16(rsp + 3, 2 + sizeof lists_none + 1);
    put_be16(rsp + 5, sizeof lists_none);
    memcpy(rsp + 7, lists_none, sizeof lists_none);
    rsp[7 + sizeof lists_none] = 0;
    ble_br_test_util_verify_tx_l2cap(2, chan.peer_cid, rsp,
                                     5 + 2 + sizeof lists_none + 1);

    ble_br_test_util_verify_tx_none();
    ble_hs_test_util_assert_mbufs_freed(NULL);
}

TEST_CASE_SELF(ble_br_pbap_pce_test_connect)
{
    const struct ble_br_gap_event *gap_event;
    struct ble_hci_ev_auth_cmp auth_cmp;
    uint8_t param_len;
    uint8_t *param;
    int rc;

    /* A connection that is not encrypted. */
    ble_br_pbap_pce_test_util_init(0);

    rc = ble_br_pbap_pce_connect(3);
    TEST_ASSERT(rc == BLE_HS_ENOTCONN);
    rc = ble_br_pbap_pce_disconnect(2);
    TEST_ASSERT(rc == BLE_HS_ENOTCONN);
    rc = ble_br_pbap_pce_pull_phonebook(2, "telecom/pb.vcf", NULL);
    TEST_ASSERT(rc == BLE_HS_ENOTCONN);
    rc = ble_br_pbap_pce_abort(2);
    TEST_ASSERT(rc == BLE_HS_ENOTCONN);

    /*** The link gets authenticated and encrypted first. */
    ble_br_test_util_ack_set(BLE_HCI_OCF_AUTH_REQUESTED, 0);
    rc = ble_br_pbap_pce_connect(2);
    TEST_ASSERT_FATAL(rc == 0);

    param = ble_hs_test_util_hci_verify_tx(BLE_HCI_OGF_LINK_CTRL,
                                           BLE_HCI_OCF_AUTH_REQUESTED, &param_len);
    TEST_ASSERT(param_len == 2);
    TEST_ASSERT(get_le16(param) == 2);
    ble_br_test_util_verify_tx_none();

    rc = ble_br_pbap_pce_connect(2);
    TEST_ASSERT(rc == BLE_HS_EALREADY);

    auth_cmp.status = 0;
    auth_cmp.conn_handle = htole16(2);
    ble_br_test_util_ack_set(BLE_HCI_OCF_SET_CONN_ENCRYPT, 0);
    ble_br_test_util_rx_evt(BLE_HCI_EVCODE_AUTH_CMP, &auth_cmp, sizeof auth_cmp);
    ble_hs_test_util_hci_verify_tx(BLE_HCI_OGF_LINK_CTRL,
                                   BLE_HCI_OCF_SET_CONN_ENCRYPT, &param_len);
    ble_br_test_util_verify_tx_none();

    ble_br_test_util_encrypt(2);

    gap_event = ble_br_test_util_gap_event_next();
    TEST_ASSERT_FATAL(gap_event != NULL);
    TEST_ASSERT(gap_event->type == BLE_BR_GAP_EVENT_ENC_CHANGE);

    /*** The service of the peer is searched for, a link to it is opened,
     * and the server is asked for a session.
     */
    ble_br_pbap_pce_test_util_open();

    /* No operation until the server accepts. */
    rc = ble_br_pbap_pce_pull_phonebook(2, "telecom/pb.vcf", NULL);
    TEST_ASSERT(rc == BLE_HS_ENOTCONN);

    /* The user of the peer takes a while to allow the access. */
    ble_br_test_util_time_advance(ble_npl_time_ms_to_ticks32(
        BLE_BR_PBAP_PCE_TEST_CONNECT_TIMEOUT_MS - 1000));
    ble_br_pbap_pce_test_util_verify_no_event();

    ble_br_pbap_pce_test_util_rx(ble_br_pbap_pce_test_connect_rsp,
                                 sizeof ble_br_pbap_pce_test_connect_rsp);
    ble_br_pbap_pce_test_util_verify_connect(0);
    ble_br_pbap_pce_test_util_verify_no_event();

    /* One server at a time. */
    rc = ble_br_pbap_pce_connect(2);
    TEST_ASSERT(rc == BLE_HS_EALREADY);

    /* Another connection. */
    rc = ble_br_pbap_pce_pull_phonebook(3, "telecom/pb.vcf", NULL);
    TEST_ASSERT(rc == BLE_HS_ENOTCONN);
    rc = ble_br_pbap_pce_disconnect(3);
    TEST_ASSERT(rc == BLE_HS_ENOTCONN);

    ble_br_pbap_pce_test_util_verify_no_timer();
    ble_br_test_util_verify_tx_none();
    ble_hs_test_util_assert_mbufs_freed(NULL);
}

TEST_CASE_SELF(ble_br_pbap_pce_test_connect_fail)
{
    static const uint8_t unauthorized[] = { 0xc1, 0x00, 0x03 };
    int rc;

    ble_br_pbap_pce_test_util_init(1);

    /*** The peer has no phone book server. */
    rc = ble_br_pbap_pce_connect(2);
    TEST_ASSERT_FATAL(rc == 0);
    ble_br_pbap_pce_test_util_sdp(0);

    ble_br_pbap_pce_test_util_verify_connect(BLE_HS_ENOENT);
    ble_br_pbap_pce_test_util_verify_no_event();
    ble_br_test_util_verify_tx_none();
    ble_br_pbap_pce_test_util_verify_no_timer();

    rc = ble_br_pbap_pce_pull_phonebook(2, "telecom/pb.vcf", NULL);
    TEST_ASSERT(rc == BLE_HS_ENOTCONN);

    /*** The peer refuses the link to its service. */
    rc = ble_br_pbap_pce_connect(2);
    TEST_ASSERT_FATAL(rc == 0);
    ble_br_pbap_pce_test_util_sdp(BLE_BR_PBAP_PCE_TEST_CHANNEL);

    ble_br_test_util_l2cap_rx_connect_rsp(&ble_br_pbap_pce_test_chan, 2,
                                          BLE_BR_L2CAP_PSM_RFCOMM, 0x0060);
    ble_br_test_util_tx_queue_clear();
    ble_br_test_util_rfcomm_rx(
        &ble_br_pbap_pce_test_chan, BLE_BR_TEST_UTIL_RFCOMM_ADDR(0, 1),
        BLE_BR_TEST_UTIL_RFCOMM_DM | BLE_BR_TEST_UTIL_RFCOMM_PF, -1, NULL, 0);

    ble_br_pbap_pce_test_util_verify_connect(BLE_HS_EREJECT);
    ble_br_pbap_pce_test_util_verify_no_event();
    ble_br_test_util_l2cap_verify_tx_disconnect(&ble_br_pbap_pce_test_chan);

    /*** The user of the peer denies the access. */
    ble_br_pbap_pce_test_util_init(1);
    rc = ble_br_pbap_pce_connect(2);
    TEST_ASSERT_FATAL(rc == 0);
    ble_br_pbap_pce_test_util_open();

    ble_br_pbap_pce_test_util_rx(unauthorized, sizeof unauthorized);
    ble_br_pbap_pce_test_util_verify_connect(BLE_HS_EAUTHEN);
    ble_br_pbap_pce_test_util_verify_no_event();
    ble_br_pbap_pce_test_util_verify_tx_close();

    /*** The server does not answer. */
    ble_br_pbap_pce_test_util_init(1);
    rc = ble_br_pbap_pce_connect(2);
    TEST_ASSERT_FATAL(rc == 0);
    ble_br_pbap_pce_test_util_open();

    ble_br_test_util_time_advance(ble_npl_time_ms_to_ticks32(
        BLE_BR_PBAP_PCE_TEST_CONNECT_TIMEOUT_MS - 1000));
    ble_br_pbap_pce_test_util_verify_no_event();
    ble_br_test_util_time_advance(ble_npl_time_ms_to_ticks32(1000));
    ble_br_pbap_pce_test_util_verify_connect(BLE_HS_ETIMEOUT);
    ble_br_pbap_pce_test_util_verify_no_event();
    ble_br_pbap_pce_test_util_verify_tx_close();

    /*** The application gives up meanwhile. */
    ble_br_pbap_pce_test_util_init(1);
    rc = ble_br_pbap_pce_connect(2);
    TEST_ASSERT_FATAL(rc == 0);
    ble_br_pbap_pce_test_util_open();

    rc = ble_br_pbap_pce_disconnect(2);
    TEST_ASSERT(rc == 0);
    ble_br_pbap_pce_test_util_verify_connect(BLE_HS_EDONE);
    ble_br_pbap_pce_test_util_verify_no_event();
    ble_br_pbap_pce_test_util_verify_tx_close();

    /*** The application gives up as the link is opened: before the peer
     * accepts the channel it is on, and before it accepts the link.
     */
    ble_br_pbap_pce_test_util_init(1);
    rc = ble_br_pbap_pce_connect(2);
    TEST_ASSERT_FATAL(rc == 0);
    ble_br_pbap_pce_test_util_sdp(BLE_BR_PBAP_PCE_TEST_CHANNEL);

    rc = ble_br_pbap_pce_disconnect(2);
    TEST_ASSERT(rc == 0);
    ble_br_pbap_pce_test_util_verify_connect(BLE_HS_EDONE);
    ble_br_pbap_pce_test_util_verify_no_event();
    rc = ble_br_pbap_pce_disconnect(2);
    TEST_ASSERT(rc == BLE_HS_ENOTCONN);
    rc = ble_br_pbap_pce_pull_phonebook(2, "telecom/pb.vcf", NULL);
    TEST_ASSERT(rc == BLE_HS_ENOTCONN);
    ble_br_test_util_tx_queue_clear();

    ble_br_test_util_time_advance(
        ble_npl_time_ms_to_ticks32(BLE_BR_PBAP_PCE_TEST_CONNECT_TIMEOUT_MS));
    ble_br_pbap_pce_test_util_verify_no_event();
    ble_br_test_util_tx_queue_clear();

    ble_br_pbap_pce_test_util_init(1);
    rc = ble_br_pbap_pce_connect(2);
    TEST_ASSERT_FATAL(rc == 0);
    ble_br_pbap_pce_test_util_sdp(BLE_BR_PBAP_PCE_TEST_CHANNEL);
    ble_br_test_util_l2cap_rx_connect_rsp(&ble_br_pbap_pce_test_chan, 2,
                                          BLE_BR_L2CAP_PSM_RFCOMM, 0x0060);
    ble_br_test_util_tx_queue_clear();

    rc = ble_br_pbap_pce_disconnect(2);
    TEST_ASSERT(rc == 0);
    ble_br_pbap_pce_test_util_verify_connect(BLE_HS_EDONE);
    ble_br_pbap_pce_test_util_verify_no_event();
    ble_br_test_util_tx_queue_clear();

    /* The peer accepts the session the link was to be on. */
    ble_br_test_util_rfcomm_rx(
        &ble_br_pbap_pce_test_chan, BLE_BR_TEST_UTIL_RFCOMM_ADDR(0, 1),
        BLE_BR_TEST_UTIL_RFCOMM_UA | BLE_BR_TEST_UTIL_RFCOMM_PF, -1, NULL, 0);
    ble_br_pbap_pce_test_util_verify_no_event();
    ble_br_test_util_tx_queue_clear();

    /*** The connection is lost as the service is searched for. */
    ble_br_pbap_pce_test_util_init(1);
    rc = ble_br_pbap_pce_connect(2);
    TEST_ASSERT_FATAL(rc == 0);
    ble_br_test_util_tx_queue_clear();

    ble_hs_test_util_hci_rx_disconn_complete_event(2, 0, BLE_ERR_CONN_SPVN_TMO);
    ble_br_pbap_pce_test_util_verify_connect(BLE_HS_ENOTCONN);
    ble_br_pbap_pce_test_util_verify_no_event();

    ble_br_pbap_pce_test_util_verify_no_timer();
    ble_br_test_util_verify_tx_none();
    ble_hs_test_util_assert_mbufs_freed(NULL);
}

TEST_CASE_SELF(ble_br_pbap_pce_test_pull_phonebook)
{
    /* Formatted name, name and phone numbers of vCard 3.0; at most 100
     * entries, from the sixth one.
     */
    static const struct ble_br_pbap_pce_pull_params params = {
        .filter = BLE_BR_PBAP_PCE_FILTER_FN | BLE_BR_PBAP_PCE_FILTER_N |
                  BLE_BR_PBAP_PCE_FILTER_TEL,
        .format = BLE_BR_PBAP_PCE_FORMAT_VCARD30,
        .max_list_count = 100,
        .list_start_offset = 5,
    };
    static const uint8_t exp_params[] = {
        0x06, 0x08, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x86, 0x07,
        0x01, 0x01, 0x04, 0x02, 0x00, 0x64, 0x05, 0x02, 0x00, 0x05,
    };
    /* All the attributes of vCard 2.1, and all the entries. */
    static const uint8_t exp_params_all[] = {
        0x06, 0x08, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x07,
        0x01, 0x00, 0x04, 0x02, 0xff, 0xff, 0x05, 0x02, 0x00, 0x00,
    };
    /* 3 new missed calls, then the first bytes of the object. */
    static const uint8_t rsp1[] = {
        0x4c, 0x00, 0x06, 0x09, 0x01, 0x03, 0x48,
        0x00, 0x08, 'B',  'E',  'G',  'I',  'N',
    };
    int rc;

    ble_br_pbap_pce_test_util_init_connected();

    /*** An object that comes in three responses. */
    rc = ble_br_pbap_pce_pull_phonebook(2, "telecom/mch.vcf", &params);
    TEST_ASSERT_FATAL(rc == 0);
    ble_br_pbap_pce_test_util_verify_tx_get("telecom/mch.vcf", "x-bt/phonebook",
                                            exp_params, sizeof exp_params);
    ble_br_pbap_pce_test_util_verify_no_event();

    /* One operation at a time. */
    rc = ble_br_pbap_pce_pull_phonebook(2, "telecom/pb.vcf", NULL);
    TEST_ASSERT(rc == BLE_HS_EBUSY);
    rc = ble_br_pbap_pce_pull_vcard_listing(2, "telecom/pb", NULL);
    TEST_ASSERT(rc == BLE_HS_EBUSY);
    rc = ble_br_pbap_pce_pull_vcard_entry(2, "telecom/pb", "1.vcf", 0,
                                          BLE_BR_PBAP_PCE_FORMAT_VCARD21);
    TEST_ASSERT(rc == BLE_HS_EBUSY);
    ble_br_test_util_verify_tx_none();

    ble_br_pbap_pce_test_util_rx_rsp(BLE_BR_PBAP_PCE_TEST_RSP_CONTINUE, rsp1,
                                     sizeof rsp1);
    ble_br_pbap_pce_test_util_verify_data("BEGIN");
    ble_br_pbap_pce_test_util_verify_no_event();
    ble_br_pbap_pce_test_util_verify_tx(ble_br_pbap_pce_test_get_next_req,
                                        sizeof ble_br_pbap_pce_test_get_next_req);
    ble_br_test_util_verify_tx_none();

    ble_br_pbap_pce_test_util_rx_body(BLE_BR_PBAP_PCE_TEST_RSP_CONTINUE, ":VCARD\r\n");
    ble_br_pbap_pce_test_util_verify_data(":VCARD\r\n");
    ble_br_pbap_pce_test_util_verify_no_event();
    ble_br_pbap_pce_test_util_verify_tx(ble_br_pbap_pce_test_get_next_req,
                                        sizeof ble_br_pbap_pce_test_get_next_req);

    rc = ble_br_pbap_pce_pull_phonebook(2, "telecom/pb.vcf", NULL);
    TEST_ASSERT(rc == BLE_HS_EBUSY);

    ble_br_pbap_pce_test_util_rx_body(BLE_BR_PBAP_PCE_TEST_RSP_SUCCESS, "END:VCARD\r\n");
    ble_br_pbap_pce_test_util_verify_data("END:VCARD\r\n");
    ble_br_pbap_pce_test_util_verify_complete_values(
        0, BLE_BR_PBAP_PCE_COMPLETE_F_NEW_MISSED_CALLS, 0, 3);
    ble_br_pbap_pce_test_util_verify_no_event();
    ble_br_test_util_verify_tx_none();

    /*** All of a phone book, which is empty: the values of the object
     * before are gone.
     */
    rc = ble_br_pbap_pce_pull_phonebook(2, "telecom/pb.vcf", NULL);
    TEST_ASSERT_FATAL(rc == 0);
    ble_br_pbap_pce_test_util_verify_tx_get("telecom/pb.vcf", "x-bt/phonebook",
                                            exp_params_all, sizeof exp_params_all);

    ble_br_pbap_pce_test_util_rx_rsp(BLE_BR_PBAP_PCE_TEST_RSP_SUCCESS,
                                     "\x49\x00\x03", 3);
    ble_br_pbap_pce_test_util_verify_complete(0);
    ble_br_pbap_pce_test_util_verify_no_event();

    ble_br_pbap_pce_test_util_verify_no_timer();
    ble_br_test_util_verify_tx_none();
    ble_hs_test_util_assert_mbufs_freed(NULL);
}

TEST_CASE_SELF(ble_br_pbap_pce_test_pull_size)
{
    static const struct ble_br_pbap_pce_pull_params params = {
        .max_list_count = 0,
    };
    static const uint8_t exp_params[] = {
        0x06, 0x08, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x07,
        0x01, 0x00, 0x04, 0x02, 0x00, 0x00, 0x05, 0x02, 0x00, 0x00,
    };
    /* 300 entries and 2 new missed calls. */
    static const uint8_t rsp[] = {
        0x4c, 0x00, 0x0a, 0x08, 0x02, 0x01, 0x2c, 0x09, 0x01, 0x02,
    };
    /* A size, then values that are not as long as they have to be, a tag
     * that is not known and a value that is cut short.
     */
    static const uint8_t rsp_bad[] = {
        0x4c, 0x00, 0x17, 0x08, 0x02, 0x00, 0x07, 0x08, 0x01, 0x09, 0x09, 0x02,
        0x00, 0x01, 0x55, 0x01, 0x00, 0x09, 0x01, 0x04, 0x08, 0x02, 0x01,
    };
    int rc;

    ble_br_pbap_pce_test_util_init_connected();

    rc = ble_br_pbap_pce_pull_phonebook(2, "telecom/mch.vcf", &params);
    TEST_ASSERT_FATAL(rc == 0);
    ble_br_pbap_pce_test_util_verify_tx_get("telecom/mch.vcf", "x-bt/phonebook",
                                            exp_params, sizeof exp_params);

    ble_br_pbap_pce_test_util_rx_rsp(BLE_BR_PBAP_PCE_TEST_RSP_SUCCESS, rsp, sizeof rsp);
    ble_br_pbap_pce_test_util_verify_complete_values(
        0, BLE_BR_PBAP_PCE_COMPLETE_F_PHONEBOOK_SIZE | BLE_BR_PBAP_PCE_COMPLETE_F_NEW_MISSED_CALLS,
        300, 2);
    ble_br_pbap_pce_test_util_verify_no_event();

    /*** Parameters that are malformed in part. */
    rc = ble_br_pbap_pce_pull_phonebook(2, "telecom/mch.vcf", &params);
    TEST_ASSERT_FATAL(rc == 0);
    ble_br_test_util_tx_queue_clear();

    ble_br_pbap_pce_test_util_rx_rsp(BLE_BR_PBAP_PCE_TEST_RSP_SUCCESS, rsp_bad,
                                     sizeof rsp_bad);
    ble_br_pbap_pce_test_util_verify_complete_values(
        0, BLE_BR_PBAP_PCE_COMPLETE_F_PHONEBOOK_SIZE | BLE_BR_PBAP_PCE_COMPLETE_F_NEW_MISSED_CALLS,
        7, 4);
    ble_br_pbap_pce_test_util_verify_no_event();

    /*** The size asked for by name. */
    rc = ble_br_pbap_pce_pull_phonebook_size(2, NULL);
    TEST_ASSERT(rc == BLE_HS_EINVAL);
    rc = ble_br_pbap_pce_pull_phonebook_size(3, "telecom/mch.vcf");
    TEST_ASSERT(rc == BLE_HS_ENOTCONN);

    rc = ble_br_pbap_pce_pull_phonebook_size(2, "telecom/mch.vcf");
    TEST_ASSERT_FATAL(rc == 0);
    ble_br_pbap_pce_test_util_verify_tx_get("telecom/mch.vcf", "x-bt/phonebook",
                                            exp_params, sizeof exp_params);
    rc = ble_br_pbap_pce_pull_phonebook_size(2, "telecom/mch.vcf");
    TEST_ASSERT(rc == BLE_HS_EBUSY);

    ble_br_pbap_pce_test_util_rx_rsp(BLE_BR_PBAP_PCE_TEST_RSP_SUCCESS, rsp, sizeof rsp);
    ble_br_pbap_pce_test_util_verify_complete_values(
        0, BLE_BR_PBAP_PCE_COMPLETE_F_PHONEBOOK_SIZE | BLE_BR_PBAP_PCE_COMPLETE_F_NEW_MISSED_CALLS,
        300, 2);
    ble_br_pbap_pce_test_util_verify_no_event();

    ble_br_test_util_verify_tx_none();
    ble_hs_test_util_assert_mbufs_freed(NULL);
}

TEST_CASE_SELF(ble_br_pbap_pce_test_pull_listing)
{
    /* By name, the entries with "555" in a number; at most 10, from the
     * third one.
     */
    static const struct ble_br_pbap_pce_listing_params params = {
        .order = BLE_BR_PBAP_PCE_ORDER_ALPHABETICAL,
        .search_attr = BLE_BR_PBAP_PCE_SEARCH_NUMBER,
        .search_value = "555",
        .max_list_count = 10,
        .list_start_offset = 2,
    };
    /* The text to search for goes as it is, with no terminator. */
    static const uint8_t exp_params[] = {
        0x01, 0x01, 0x01, 0x02, 0x03, '5',  '5',  '5',  0x03, 0x01,
        0x01, 0x04, 0x02, 0x00, 0x0a, 0x05, 0x02, 0x00, 0x02,
    };
    /* By sound, with nothing to search for. */
    static const struct ble_br_pbap_pce_listing_params params_no_search = {
        .order = BLE_BR_PBAP_PCE_ORDER_PHONETICAL,
        .search_attr = BLE_BR_PBAP_PCE_SEARCH_SOUND,
        .search_value = "",
        .max_list_count = 1,
    };
    static const uint8_t exp_params_no_search[] = {
        0x01, 0x01, 0x02, 0x04, 0x02, 0x00, 0x01, 0x05, 0x02, 0x00, 0x00,
    };
    /* 12 entries, then the listing. */
    static const uint8_t rsp[] = {
        0x4c, 0x00, 0x07, 0x08, 0x02, 0x00, 0x0c,
        0x49, 0x00, 0x06, '<',  '/',  '>',
    };
    int rc;

    ble_br_pbap_pce_test_util_init_connected();

    /*** The server goes to the root folder, then down to the folder. */
    rc = ble_br_pbap_pce_pull_vcard_listing(2, "telecom/pb", &params);
    TEST_ASSERT_FATAL(rc == 0);
    ble_br_pbap_pce_test_util_verify_tx_setpath("");

    rc = ble_br_pbap_pce_pull_vcard_listing(2, "telecom/pb", &params);
    TEST_ASSERT(rc == BLE_HS_EBUSY);

    ble_br_pbap_pce_test_util_rx_rsp(BLE_BR_PBAP_PCE_TEST_RSP_SUCCESS, NULL, 0);
    ble_br_pbap_pce_test_util_verify_tx_setpath("telecom");
    ble_br_pbap_pce_test_util_rx_rsp(BLE_BR_PBAP_PCE_TEST_RSP_SUCCESS, NULL, 0);
    ble_br_pbap_pce_test_util_verify_tx_setpath("pb");
    ble_br_pbap_pce_test_util_verify_no_event();

    rc = ble_br_pbap_pce_pull_vcard_listing(2, "telecom/pb", &params);
    TEST_ASSERT(rc == BLE_HS_EBUSY);

    ble_br_pbap_pce_test_util_rx_rsp(BLE_BR_PBAP_PCE_TEST_RSP_SUCCESS, NULL, 0);
    ble_br_pbap_pce_test_util_verify_tx_get("", "x-bt/vcard-listing",
                                            exp_params, sizeof exp_params);
    ble_br_pbap_pce_test_util_verify_no_event();

    ble_br_pbap_pce_test_util_rx_rsp(BLE_BR_PBAP_PCE_TEST_RSP_SUCCESS, rsp, sizeof rsp);
    ble_br_pbap_pce_test_util_verify_data("</>");
    ble_br_pbap_pce_test_util_verify_complete_values(
        0, BLE_BR_PBAP_PCE_COMPLETE_F_PHONEBOOK_SIZE, 12, 0);
    ble_br_pbap_pce_test_util_verify_no_event();

    /*** The server is in the folder already. */
    rc = ble_br_pbap_pce_pull_vcard_listing(2, "telecom/pb", &params_no_search);
    TEST_ASSERT_FATAL(rc == 0);
    ble_br_pbap_pce_test_util_verify_tx_get("", "x-bt/vcard-listing",
                                            exp_params_no_search,
                                            sizeof exp_params_no_search);
    ble_br_pbap_pce_test_util_rx_body(BLE_BR_PBAP_PCE_TEST_RSP_SUCCESS, "<a/>");
    ble_br_pbap_pce_test_util_verify_data("<a/>");
    ble_br_pbap_pce_test_util_verify_complete(0);

    /*** Another folder, from the root again. */
    rc = ble_br_pbap_pce_pull_vcard_listing(2, "telecom/ich", NULL);
    TEST_ASSERT_FATAL(rc == 0);
    ble_br_pbap_pce_test_util_verify_tx_setpath("");
    ble_br_pbap_pce_test_util_rx_rsp(BLE_BR_PBAP_PCE_TEST_RSP_SUCCESS, NULL, 0);
    ble_br_pbap_pce_test_util_verify_tx_setpath("telecom");
    ble_br_pbap_pce_test_util_rx_rsp(BLE_BR_PBAP_PCE_TEST_RSP_SUCCESS, NULL, 0);
    ble_br_pbap_pce_test_util_verify_tx_setpath("ich");
    ble_br_pbap_pce_test_util_rx_rsp(BLE_BR_PBAP_PCE_TEST_RSP_SUCCESS, NULL, 0);
    ble_br_pbap_pce_test_util_verify_tx_get("", "x-bt/vcard-listing",
                                            ble_br_pbap_pce_test_params_all,
                                            sizeof ble_br_pbap_pce_test_params_all);
    ble_br_pbap_pce_test_util_rx_body(BLE_BR_PBAP_PCE_TEST_RSP_SUCCESS, "<b/>");
    ble_br_pbap_pce_test_util_verify_data("<b/>");
    ble_br_pbap_pce_test_util_verify_complete(0);

    /*** The root folder. */
    rc = ble_br_pbap_pce_pull_vcard_listing(2, "", NULL);
    TEST_ASSERT_FATAL(rc == 0);
    ble_br_pbap_pce_test_util_verify_tx_setpath("");
    ble_br_pbap_pce_test_util_rx_rsp(BLE_BR_PBAP_PCE_TEST_RSP_SUCCESS, NULL, 0);
    ble_br_pbap_pce_test_util_verify_tx_get("", "x-bt/vcard-listing",
                                            ble_br_pbap_pce_test_params_all,
                                            sizeof ble_br_pbap_pce_test_params_all);
    ble_br_pbap_pce_test_util_rx_body(BLE_BR_PBAP_PCE_TEST_RSP_SUCCESS, "<c/>");
    ble_br_pbap_pce_test_util_verify_data("<c/>");
    ble_br_pbap_pce_test_util_verify_complete(0);

    /* It is where the server is now. */
    ble_br_pbap_pce_test_util_pull_listing("");

    ble_br_pbap_pce_test_util_verify_no_event();
    ble_br_test_util_verify_tx_none();
    ble_hs_test_util_assert_mbufs_freed(NULL);
}

TEST_CASE_SELF(ble_br_pbap_pce_test_pull_entry)
{
    /* Name and phone numbers, as vCard 3.0. */
    static const uint8_t exp_params[] = {
        0x06, 0x08, 0x00, 0x00, 0x00, 0x00, 0x00,
        0x00, 0x00, 0x84, 0x07, 0x01, 0x01,
    };
    /* The time stamp of a call, as vCard 2.1. */
    static const uint8_t exp_params_call[] = {
        0x06, 0x08, 0x00, 0x00, 0x00, 0x00, 0x10,
        0x00, 0x00, 0x00, 0x07, 0x01, 0x00,
    };
    int rc;

    ble_br_pbap_pce_test_util_init_connected();

    /*** The server goes to the folder of the entry first. */
    rc = ble_br_pbap_pce_pull_vcard_entry(2, "telecom/pb", "1.vcf",
                                          BLE_BR_PBAP_PCE_FILTER_N |
                                              BLE_BR_PBAP_PCE_FILTER_TEL,
                                          BLE_BR_PBAP_PCE_FORMAT_VCARD30);
    TEST_ASSERT_FATAL(rc == 0);
    ble_br_pbap_pce_test_util_verify_tx_setpath("");
    ble_br_pbap_pce_test_util_rx_rsp(BLE_BR_PBAP_PCE_TEST_RSP_SUCCESS, NULL, 0);
    ble_br_pbap_pce_test_util_verify_tx_setpath("telecom");
    ble_br_pbap_pce_test_util_rx_rsp(BLE_BR_PBAP_PCE_TEST_RSP_SUCCESS, NULL, 0);
    ble_br_pbap_pce_test_util_verify_tx_setpath("pb");
    ble_br_pbap_pce_test_util_rx_rsp(BLE_BR_PBAP_PCE_TEST_RSP_SUCCESS, NULL, 0);
    ble_br_pbap_pce_test_util_verify_tx_get("1.vcf", "x-bt/vcard", exp_params,
                                            sizeof exp_params);

    ble_br_pbap_pce_test_util_rx_body(BLE_BR_PBAP_PCE_TEST_RSP_CONTINUE, "BEGIN:");
    ble_br_pbap_pce_test_util_verify_data("BEGIN:");
    ble_br_pbap_pce_test_util_verify_tx(ble_br_pbap_pce_test_get_next_req,
                                        sizeof ble_br_pbap_pce_test_get_next_req);
    ble_br_pbap_pce_test_util_rx_body(BLE_BR_PBAP_PCE_TEST_RSP_SUCCESS, "VCARD");
    ble_br_pbap_pce_test_util_verify_data("VCARD");
    ble_br_pbap_pce_test_util_verify_complete(0);
    ble_br_pbap_pce_test_util_verify_no_event();

    /*** Another entry of the folder. */
    rc = ble_br_pbap_pce_pull_vcard_entry(2, "telecom/pb", "25.vcf",
                                          BLE_BR_PBAP_PCE_FILTER_CALL_DATETIME,
                                          BLE_BR_PBAP_PCE_FORMAT_VCARD21);
    TEST_ASSERT_FATAL(rc == 0);
    ble_br_pbap_pce_test_util_verify_tx_get("25.vcf", "x-bt/vcard", exp_params_call,
                                            sizeof exp_params_call);
    ble_br_pbap_pce_test_util_rx_body(BLE_BR_PBAP_PCE_TEST_RSP_SUCCESS, "x");
    ble_br_pbap_pce_test_util_verify_data("x");
    ble_br_pbap_pce_test_util_verify_complete(0);

    /* The listing of the folder needs no change of folder either. */
    ble_br_pbap_pce_test_util_pull_listing("telecom/pb");

    ble_br_pbap_pce_test_util_verify_no_event();
    ble_br_test_util_verify_tx_none();
    ble_hs_test_util_assert_mbufs_freed(NULL);
}

TEST_CASE_SELF(ble_br_pbap_pce_test_errors)
{
    static const struct {
        uint8_t code;
        int status;
    } cases[] = {
        { BLE_BR_PBAP_PCE_TEST_RSP_NOT_FOUND,    BLE_HS_ENOENT  },
        { BLE_BR_PBAP_PCE_TEST_RSP_UNAUTHORIZED, BLE_HS_EAUTHEN },
        { BLE_BR_PBAP_PCE_TEST_RSP_FORBIDDEN,    BLE_HS_EAUTHOR },
        { BLE_BR_PBAP_PCE_TEST_RSP_UNAVAILABLE,  BLE_HS_EAGAIN  },
        { 0xc0,                                  BLE_HS_EINVAL  },
        { 0xd1,                                  BLE_HS_ENOTSUP },
        { 0xd0,                                  BLE_HS_EREJECT },
    };
    /* The size of a phone book, which is of no use with an error. */
    static const uint8_t rsp[] = { 0x4c, 0x00, 0x07, 0x08, 0x02, 0x00, 0x0c };
    unsigned int i;
    int rc;

    ble_br_pbap_pce_test_util_init_connected();

    /*** The server refuses to give an object. */
    for (i = 0; i < sizeof cases / sizeof cases[0]; i++) {
        rc = ble_br_pbap_pce_pull_phonebook(2, "telecom/pb.vcf", NULL);
        TEST_ASSERT_FATAL(rc == 0);
        ble_br_test_util_tx_queue_clear();

        ble_br_pbap_pce_test_util_rx_rsp(cases[i].code, rsp, sizeof rsp);
        ble_br_pbap_pce_test_util_verify_complete(cases[i].status);
        ble_br_pbap_pce_test_util_verify_no_event();
        ble_br_test_util_verify_tx_none();
    }

    /*** The server refuses in the middle of an object. */
    rc = ble_br_pbap_pce_pull_phonebook(2, "telecom/pb.vcf", NULL);
    TEST_ASSERT_FATAL(rc == 0);
    ble_br_test_util_tx_queue_clear();

    ble_br_pbap_pce_test_util_rx_body(BLE_BR_PBAP_PCE_TEST_RSP_CONTINUE, "ab");
    ble_br_pbap_pce_test_util_verify_data("ab");
    ble_br_pbap_pce_test_util_verify_tx(ble_br_pbap_pce_test_get_next_req,
                                        sizeof ble_br_pbap_pce_test_get_next_req);
    ble_br_pbap_pce_test_util_rx_rsp(BLE_BR_PBAP_PCE_TEST_RSP_UNAVAILABLE, NULL, 0);
    ble_br_pbap_pce_test_util_verify_complete(BLE_HS_EAGAIN);
    ble_br_pbap_pce_test_util_verify_no_event();

    /*** The server has no such folder: the object is not asked for. */
    for (i = 0; i < 4; i++) {
        rc = ble_br_pbap_pce_pull_vcard_listing(2, "telecom/none", NULL);
        TEST_ASSERT_FATAL(rc == 0);
        ble_br_pbap_pce_test_util_verify_tx_setpath("");
        ble_br_pbap_pce_test_util_rx_rsp(BLE_BR_PBAP_PCE_TEST_RSP_SUCCESS, NULL, 0);
        ble_br_pbap_pce_test_util_verify_tx_setpath("telecom");
        ble_br_pbap_pce_test_util_rx_rsp(BLE_BR_PBAP_PCE_TEST_RSP_SUCCESS, NULL, 0);
        ble_br_pbap_pce_test_util_verify_tx_setpath("none");
        ble_br_pbap_pce_test_util_rx_rsp(cases[i].code, NULL, 0);
        ble_br_pbap_pce_test_util_verify_complete(cases[i].status);
        ble_br_pbap_pce_test_util_verify_no_event();
        ble_br_test_util_verify_tx_none();
    }

    /* The server stayed in the folder above. */
    ble_br_pbap_pce_test_util_pull_listing("telecom");
    ble_br_pbap_pce_test_util_rx_rsp(BLE_BR_PBAP_PCE_TEST_RSP_NOT_FOUND, NULL, 0);
    ble_br_pbap_pce_test_util_verify_complete(BLE_HS_ENOENT);

    /*** The server does not go to the root folder: it is where it was. */
    rc = ble_br_pbap_pce_pull_vcard_listing(2, "telecom/pb", NULL);
    TEST_ASSERT_FATAL(rc == 0);
    ble_br_pbap_pce_test_util_verify_tx_setpath("");
    ble_br_pbap_pce_test_util_rx_rsp(BLE_BR_PBAP_PCE_TEST_RSP_FORBIDDEN, NULL, 0);
    ble_br_pbap_pce_test_util_verify_complete(BLE_HS_EAUTHOR);

    ble_br_pbap_pce_test_util_pull_listing("telecom");

    ble_br_pbap_pce_test_util_verify_no_event();
    ble_br_test_util_verify_tx_none();
    ble_hs_test_util_assert_mbufs_freed(NULL);
}

TEST_CASE_SELF(ble_br_pbap_pce_test_invalid)
{
    /* Names of 33 and 32 characters. */
    static const char long_name[] = "telecom/0123456789012345678901234";
    static const char max_name[] = "telecom/012345678901234567890123";
    static const char long_entry[] = "01234567890123456789012345678.vcf";
    static const uint8_t max_search_params[] = {
        0x01, 0x01, 0x00, 0x02, 0x20, 'a',  'a',  'a',  'a',  'a',  'a',  'a',
        'a',  'a',  'a',  'a',  'a',  'a',  'a',  'a',  'a',  'a',  'a',  'a',
        'a',  'a',  'a',  'a',  'a',  'a',  'a',  'a',  'a',  'a',  'a',  'a',
        'a',  0x03, 0x01, 0x00, 0x04, 0x02, 0x00, 0x00, 0x05, 0x02, 0x00, 0x00,
    };
    struct ble_br_pbap_pce_listing_params params;
    struct ble_br_pbap_pce_pull_params pull_params;
    char search[BLE_BR_PBAP_PCE_SEARCH_MAX_LEN + 2];
    int rc;

    ble_br_pbap_pce_test_util_init_connected();

    rc = ble_br_pbap_pce_init(NULL, NULL);
    TEST_ASSERT(rc == BLE_HS_EINVAL);

    rc = ble_br_pbap_pce_pull_phonebook(2, NULL, NULL);
    TEST_ASSERT(rc == BLE_HS_EINVAL);
    rc = ble_br_pbap_pce_pull_phonebook(2, "", NULL);
    TEST_ASSERT(rc == BLE_HS_EINVAL);
    rc = ble_br_pbap_pce_pull_phonebook(2, long_name, NULL);
    TEST_ASSERT(rc == BLE_HS_EINVAL);
    rc = ble_br_pbap_pce_pull_phonebook(2, "/telecom/pb.vcf", NULL);
    TEST_ASSERT(rc == BLE_HS_EINVAL);

    rc = ble_br_pbap_pce_pull_vcard_listing(2, NULL, NULL);
    TEST_ASSERT(rc == BLE_HS_EINVAL);
    rc = ble_br_pbap_pce_pull_vcard_listing(2, long_name, NULL);
    TEST_ASSERT(rc == BLE_HS_EINVAL);
    rc = ble_br_pbap_pce_pull_vcard_listing(2, "telecom/", NULL);
    TEST_ASSERT(rc == BLE_HS_EINVAL);
    rc = ble_br_pbap_pce_pull_vcard_listing(2, "telecom//pb", NULL);
    TEST_ASSERT(rc == BLE_HS_EINVAL);

    rc = ble_br_pbap_pce_pull_vcard_entry(2, NULL, "1.vcf", 0, 0);
    TEST_ASSERT(rc == BLE_HS_EINVAL);
    rc = ble_br_pbap_pce_pull_vcard_entry(2, "telecom/pb", NULL, 0, 0);
    TEST_ASSERT(rc == BLE_HS_EINVAL);
    rc = ble_br_pbap_pce_pull_vcard_entry(2, "telecom/pb", "", 0, 0);
    TEST_ASSERT(rc == BLE_HS_EINVAL);
    rc = ble_br_pbap_pce_pull_vcard_entry(2, "telecom/pb", "pb/1.vcf", 0, 0);
    TEST_ASSERT(rc == BLE_HS_EINVAL);
    rc = ble_br_pbap_pce_pull_vcard_entry(2, "telecom/pb", long_entry, 0, 0);
    TEST_ASSERT(rc == BLE_HS_EINVAL);

    memset(&params, 0, sizeof params);
    memset(search, 'a', sizeof search - 1);
    search[sizeof search - 1] = '\0';
    params.search_value = search;
    rc = ble_br_pbap_pce_pull_vcard_listing(2, "", &params);
    TEST_ASSERT(rc == BLE_HS_EINVAL);

    /* An order, an attribute to search by and formats there are not. */
    memset(&params, 0, sizeof params);
    params.max_list_count = 1;
    params.order = BLE_BR_PBAP_PCE_ORDER_PHONETICAL + 1;
    rc = ble_br_pbap_pce_pull_vcard_listing(2, "", &params);
    TEST_ASSERT(rc == BLE_HS_EINVAL);
    params.order = BLE_BR_PBAP_PCE_ORDER_INDEXED;
    params.search_attr = BLE_BR_PBAP_PCE_SEARCH_SOUND + 1;
    rc = ble_br_pbap_pce_pull_vcard_listing(2, "", &params);
    TEST_ASSERT(rc == BLE_HS_EINVAL);

    memset(&pull_params, 0, sizeof pull_params);
    pull_params.max_list_count = 1;
    pull_params.format = BLE_BR_PBAP_PCE_FORMAT_VCARD30 + 1;
    rc = ble_br_pbap_pce_pull_phonebook(2, "telecom/pb.vcf", &pull_params);
    TEST_ASSERT(rc == BLE_HS_EINVAL);
    rc = ble_br_pbap_pce_pull_vcard_entry(2, "telecom/pb", "1.vcf", 0,
                                          BLE_BR_PBAP_PCE_FORMAT_VCARD30 + 1);
    TEST_ASSERT(rc == BLE_HS_EINVAL);

    memset(&params, 0, sizeof params);
    params.search_value = search;

    rc = ble_br_pbap_pce_abort(2);
    TEST_ASSERT(rc == BLE_HS_ENOENT);
    rc = ble_br_pbap_pce_next(2);
    TEST_ASSERT(rc == BLE_HS_EALREADY);
    rc = ble_br_pbap_pce_next(3);
    TEST_ASSERT(rc == BLE_HS_ENOTCONN);
    rc = ble_br_pbap_pce_set_flow_control(3, true);
    TEST_ASSERT(rc == BLE_HS_ENOTCONN);

    ble_br_pbap_pce_test_util_verify_no_event();
    ble_br_test_util_verify_tx_none();

    /*** The longest names and text there are. */
    rc = ble_br_pbap_pce_pull_phonebook(2, max_name, NULL);
    TEST_ASSERT_FATAL(rc == 0);
    ble_br_test_util_tx_queue_clear();
    ble_br_pbap_pce_test_util_rx_rsp(BLE_BR_PBAP_PCE_TEST_RSP_NOT_FOUND, NULL, 0);
    ble_br_pbap_pce_test_util_verify_complete(BLE_HS_ENOENT);

    search[sizeof search - 2] = '\0';
    rc = ble_br_pbap_pce_pull_vcard_listing(2, "", &params);
    TEST_ASSERT_FATAL(rc == 0);
    ble_br_pbap_pce_test_util_verify_tx_get(
        "", "x-bt/vcard-listing", max_search_params, sizeof max_search_params);

    ble_br_pbap_pce_test_util_verify_no_event();
    ble_hs_test_util_assert_mbufs_freed(NULL);
}

TEST_CASE_SELF(ble_br_pbap_pce_test_abort)
{
    int rc;

    ble_br_pbap_pce_test_util_init_connected();

    rc = ble_br_pbap_pce_abort(2);
    TEST_ASSERT(rc == BLE_HS_ENOENT);
    rc = ble_br_pbap_pce_abort(3);
    TEST_ASSERT(rc == BLE_HS_ENOTCONN);

    /*** In the middle of an object: the server is told when it is its turn
     * to listen, and what it sends meanwhile is dropped.
     */
    rc = ble_br_pbap_pce_pull_phonebook(2, "telecom/pb.vcf", NULL);
    TEST_ASSERT_FATAL(rc == 0);
    ble_br_test_util_tx_queue_clear();

    ble_br_pbap_pce_test_util_rx_body(BLE_BR_PBAP_PCE_TEST_RSP_CONTINUE, "ab");
    ble_br_pbap_pce_test_util_verify_data("ab");
    ble_br_pbap_pce_test_util_verify_tx(ble_br_pbap_pce_test_get_next_req,
                                        sizeof ble_br_pbap_pce_test_get_next_req);

    rc = ble_br_pbap_pce_abort(2);
    TEST_ASSERT(rc == 0);
    rc = ble_br_pbap_pce_abort(2);
    TEST_ASSERT(rc == BLE_HS_EALREADY);
    ble_br_test_util_verify_tx_none();
    ble_br_pbap_pce_test_util_verify_no_event();

    /* Still one operation at a time. */
    rc = ble_br_pbap_pce_pull_phonebook(2, "telecom/pb.vcf", NULL);
    TEST_ASSERT(rc == BLE_HS_EBUSY);

    ble_br_pbap_pce_test_util_rx_body(BLE_BR_PBAP_PCE_TEST_RSP_CONTINUE, "cd");
    ble_br_pbap_pce_test_util_verify_tx(ble_br_pbap_pce_test_abort_req,
                                        sizeof ble_br_pbap_pce_test_abort_req);
    ble_br_test_util_verify_tx_none();
    ble_br_pbap_pce_test_util_verify_no_event();

    ble_br_pbap_pce_test_util_rx_rsp(BLE_BR_PBAP_PCE_TEST_RSP_SUCCESS, NULL, 0);
    ble_br_pbap_pce_test_util_verify_complete(BLE_HS_EPREEMPTED);
    ble_br_pbap_pce_test_util_verify_no_event();

    /*** The object ends before the server can be told. */
    rc = ble_br_pbap_pce_pull_phonebook(2, "telecom/pb.vcf", NULL);
    TEST_ASSERT_FATAL(rc == 0);
    ble_br_test_util_tx_queue_clear();
    rc = ble_br_pbap_pce_abort(2);
    TEST_ASSERT(rc == 0);

    ble_br_pbap_pce_test_util_rx_body(BLE_BR_PBAP_PCE_TEST_RSP_SUCCESS, "ab");
    ble_br_pbap_pce_test_util_verify_complete(BLE_HS_EPREEMPTED);
    ble_br_pbap_pce_test_util_verify_no_event();
    ble_br_test_util_verify_tx_none();

    /*** From the callback that gets a piece of the object. */
    rc = ble_br_pbap_pce_pull_phonebook(2, "telecom/pb.vcf", NULL);
    TEST_ASSERT_FATAL(rc == 0);
    ble_br_test_util_tx_queue_clear();

    ble_br_pbap_pce_test_data_abort = 1;
    ble_br_pbap_pce_test_util_rx_body(BLE_BR_PBAP_PCE_TEST_RSP_CONTINUE, "ab");
    ble_br_pbap_pce_test_util_verify_data("ab");
    ble_br_pbap_pce_test_util_verify_no_event();
    ble_br_pbap_pce_test_util_verify_tx(ble_br_pbap_pce_test_abort_req,
                                        sizeof ble_br_pbap_pce_test_abort_req);
    ble_br_test_util_verify_tx_none();

    ble_br_pbap_pce_test_util_rx_rsp(BLE_BR_PBAP_PCE_TEST_RSP_SUCCESS, NULL, 0);
    ble_br_pbap_pce_test_util_verify_complete(BLE_HS_EPREEMPTED);

    /* The last piece of the object. */
    rc = ble_br_pbap_pce_pull_phonebook(2, "telecom/pb.vcf", NULL);
    TEST_ASSERT_FATAL(rc == 0);
    ble_br_test_util_tx_queue_clear();

    ble_br_pbap_pce_test_data_abort = 1;
    ble_br_pbap_pce_test_util_rx_body(BLE_BR_PBAP_PCE_TEST_RSP_SUCCESS, "ab");
    ble_br_pbap_pce_test_util_verify_data("ab");
    ble_br_pbap_pce_test_util_verify_complete(BLE_HS_EPREEMPTED);
    ble_br_pbap_pce_test_util_verify_no_event();
    ble_br_test_util_verify_tx_none();

    /*** As the server changes folder: it goes where it was asked to, and
     * the object is not asked for.
     */
    rc = ble_br_pbap_pce_pull_vcard_listing(2, "telecom/pb", NULL);
    TEST_ASSERT_FATAL(rc == 0);
    ble_br_pbap_pce_test_util_verify_tx_setpath("");
    ble_br_pbap_pce_test_util_rx_rsp(BLE_BR_PBAP_PCE_TEST_RSP_SUCCESS, NULL, 0);
    ble_br_pbap_pce_test_util_verify_tx_setpath("telecom");

    rc = ble_br_pbap_pce_abort(2);
    TEST_ASSERT(rc == 0);
    ble_br_test_util_verify_tx_none();
    ble_br_pbap_pce_test_util_verify_no_event();

    ble_br_pbap_pce_test_util_rx_rsp(BLE_BR_PBAP_PCE_TEST_RSP_SUCCESS, NULL, 0);
    ble_br_pbap_pce_test_util_verify_complete(BLE_HS_EPREEMPTED);
    ble_br_pbap_pce_test_util_verify_no_event();
    ble_br_test_util_verify_tx_none();

    ble_br_pbap_pce_test_util_pull_listing("telecom");
    ble_br_pbap_pce_test_util_rx_body(BLE_BR_PBAP_PCE_TEST_RSP_SUCCESS, "x");
    ble_br_pbap_pce_test_util_verify_data("x");
    ble_br_pbap_pce_test_util_verify_complete(0);

    ble_br_pbap_pce_test_util_verify_no_timer();
    ble_br_test_util_verify_tx_none();
    ble_hs_test_util_assert_mbufs_freed(NULL);
}

TEST_CASE_SELF(ble_br_pbap_pce_test_timeout)
{
    int rc;

    /*** The server stops in the middle of an object. */
    ble_br_pbap_pce_test_util_init_connected();

    rc = ble_br_pbap_pce_pull_phonebook(2, "telecom/pb.vcf", NULL);
    TEST_ASSERT_FATAL(rc == 0);
    ble_br_test_util_tx_queue_clear();
    ble_br_pbap_pce_test_util_rx_body(BLE_BR_PBAP_PCE_TEST_RSP_CONTINUE, "ab");
    ble_br_pbap_pce_test_util_verify_data("ab");
    ble_br_pbap_pce_test_util_verify_tx(ble_br_pbap_pce_test_get_next_req,
                                        sizeof ble_br_pbap_pce_test_get_next_req);

    TEST_ASSERT(ble_br_test_util_time_advance(ble_npl_time_ms_to_ticks32(
                    BLE_BR_PBAP_PCE_TEST_RSP_TIMEOUT_MS - 1000)) ==
                (int32_t)ble_npl_time_ms_to_ticks32(1000));
    ble_br_pbap_pce_test_util_verify_no_event();
    ble_br_test_util_verify_tx_none();

    ble_br_test_util_time_advance(ble_npl_time_ms_to_ticks32(1000));
    ble_br_pbap_pce_test_util_verify_complete(BLE_HS_ETIMEOUT);
    ble_br_pbap_pce_test_util_verify_disconnect_reason(BLE_HS_ETIMEOUT);
    ble_br_pbap_pce_test_util_verify_no_event();
    ble_br_pbap_pce_test_util_verify_tx_close();

    rc = ble_br_pbap_pce_pull_phonebook(2, "telecom/pb.vcf", NULL);
    TEST_ASSERT(rc == BLE_HS_ENOTCONN);
    ble_br_pbap_pce_test_util_verify_no_timer();

    /*** The server does not change folder. */
    ble_br_pbap_pce_test_util_init_connected();

    rc = ble_br_pbap_pce_pull_vcard_listing(2, "telecom", NULL);
    TEST_ASSERT_FATAL(rc == 0);
    ble_br_pbap_pce_test_util_verify_tx_setpath("");

    ble_br_test_util_time_advance(
        ble_npl_time_ms_to_ticks32(BLE_BR_PBAP_PCE_TEST_RSP_TIMEOUT_MS));
    ble_br_pbap_pce_test_util_verify_complete(BLE_HS_ETIMEOUT);
    ble_br_pbap_pce_test_util_verify_disconnect();
    ble_br_pbap_pce_test_util_verify_no_event();
    ble_br_pbap_pce_test_util_verify_tx_close();

    /*** The server sends something that is no response. */
    ble_br_pbap_pce_test_util_init_connected();

    rc = ble_br_pbap_pce_pull_phonebook(2, "telecom/pb.vcf", NULL);
    TEST_ASSERT_FATAL(rc == 0);
    ble_br_test_util_tx_queue_clear();

    ble_br_pbap_pce_test_util_rx("\xa0\xff\xff", 3);
    ble_br_pbap_pce_test_util_verify_complete(BLE_HS_EBADDATA);
    ble_br_pbap_pce_test_util_verify_disconnect_reason(BLE_HS_EBADDATA);
    ble_br_pbap_pce_test_util_verify_no_event();
    ble_br_pbap_pce_test_util_verify_tx_close();

    /*** The server sends something with no operation in course. */
    ble_br_pbap_pce_test_util_init_connected();

    ble_br_pbap_pce_test_util_rx("\xa0\x00\x03", 3);
    ble_br_pbap_pce_test_util_verify_disconnect_reason(BLE_HS_EBADDATA);
    ble_br_pbap_pce_test_util_verify_no_event();
    ble_br_pbap_pce_test_util_verify_tx_close();

    ble_hs_test_util_assert_mbufs_freed(NULL);
}

TEST_CASE_SELF(ble_br_pbap_pce_test_link_closed)
{
    int rc;

    /*** The peer closes the link in the middle of an object. */
    ble_br_pbap_pce_test_util_init_connected();

    rc = ble_br_pbap_pce_pull_phonebook(2, "telecom/pb.vcf", NULL);
    TEST_ASSERT_FATAL(rc == 0);
    ble_br_test_util_tx_queue_clear();
    ble_br_pbap_pce_test_util_rx_body(BLE_BR_PBAP_PCE_TEST_RSP_CONTINUE, "ab");
    ble_br_pbap_pce_test_util_verify_data("ab");
    ble_br_test_util_tx_queue_clear();

    ble_br_test_util_rfcomm_rx(
        &ble_br_pbap_pce_test_chan,
        BLE_BR_TEST_UTIL_RFCOMM_ADDR(BLE_BR_PBAP_PCE_TEST_DLCI, 0),
        BLE_BR_TEST_UTIL_RFCOMM_DISC | BLE_BR_TEST_UTIL_RFCOMM_PF, -1, NULL, 0);
    ble_br_test_util_tx_queue_clear();

    ble_br_pbap_pce_test_util_verify_complete(BLE_HS_ENOTCONN);
    ble_br_pbap_pce_test_util_verify_disconnect_reason(BLE_HS_ENOTCONN);
    ble_br_pbap_pce_test_util_verify_no_event();

    rc = ble_br_pbap_pce_pull_phonebook(2, "telecom/pb.vcf", NULL);
    TEST_ASSERT(rc == BLE_HS_ENOTCONN);
    ble_br_pbap_pce_test_util_verify_no_timer();

    /*** With no operation in course. */
    ble_br_pbap_pce_test_util_init_connected();

    ble_br_test_util_rfcomm_rx(
        &ble_br_pbap_pce_test_chan,
        BLE_BR_TEST_UTIL_RFCOMM_ADDR(BLE_BR_PBAP_PCE_TEST_DLCI, 0),
        BLE_BR_TEST_UTIL_RFCOMM_DISC | BLE_BR_TEST_UTIL_RFCOMM_PF, -1, NULL, 0);
    ble_br_test_util_tx_queue_clear();

    ble_br_pbap_pce_test_util_verify_disconnect();
    ble_br_pbap_pce_test_util_verify_no_event();

    /*** The peer closes the session all the links are on, as the server
     * changes folder.
     */
    ble_br_pbap_pce_test_util_init_connected();

    rc = ble_br_pbap_pce_pull_vcard_listing(2, "telecom", NULL);
    TEST_ASSERT_FATAL(rc == 0);
    ble_br_test_util_tx_queue_clear();

    ble_br_test_util_rfcomm_rx(
        &ble_br_pbap_pce_test_chan, BLE_BR_TEST_UTIL_RFCOMM_ADDR(0, 0),
        BLE_BR_TEST_UTIL_RFCOMM_DISC | BLE_BR_TEST_UTIL_RFCOMM_PF, -1, NULL, 0);
    ble_br_test_util_tx_queue_clear();

    ble_br_pbap_pce_test_util_verify_complete(BLE_HS_ENOTCONN);
    ble_br_pbap_pce_test_util_verify_disconnect();
    ble_br_pbap_pce_test_util_verify_no_event();

    ble_hs_test_util_assert_mbufs_freed(NULL);
}

TEST_CASE_SELF(ble_br_pbap_pce_test_conn_lost)
{
    int rc;

    /*** In the middle of an object. */
    ble_br_pbap_pce_test_util_init_connected();

    rc = ble_br_pbap_pce_pull_phonebook(2, "telecom/pb.vcf", NULL);
    TEST_ASSERT_FATAL(rc == 0);
    ble_br_test_util_tx_queue_clear();
    ble_br_pbap_pce_test_util_rx_body(BLE_BR_PBAP_PCE_TEST_RSP_CONTINUE, "ab");
    ble_br_pbap_pce_test_util_verify_data("ab");
    ble_br_test_util_tx_queue_clear();

    ble_hs_test_util_hci_rx_disconn_complete_event(2, 0, BLE_ERR_CONN_SPVN_TMO);
    ble_br_pbap_pce_test_util_verify_complete(BLE_HS_ENOTCONN);
    ble_br_pbap_pce_test_util_verify_disconnect_reason(BLE_HS_ENOTCONN);
    ble_br_pbap_pce_test_util_verify_no_event();

    rc = ble_br_pbap_pce_pull_phonebook(2, "telecom/pb.vcf", NULL);
    TEST_ASSERT(rc == BLE_HS_ENOTCONN);
    ble_br_pbap_pce_test_util_verify_no_timer();
    ble_br_test_util_verify_tx_none();

    /*** With no operation in course; the server is found again on the
     * next connection, in its root folder.
     */
    ble_br_pbap_pce_test_util_init_folder("telecom");

    ble_hs_test_util_hci_rx_disconn_complete_event(2, 0, BLE_ERR_CONN_SPVN_TMO);
    ble_br_pbap_pce_test_util_verify_disconnect();
    ble_br_pbap_pce_test_util_verify_no_event();

    ble_br_test_util_gap_event_next();
    ble_br_test_util_create_conn(2, ble_br_pbap_pce_test_addr, 1);
    ble_br_pbap_pce_test_util_connect();

    rc = ble_br_pbap_pce_pull_vcard_listing(2, "telecom", NULL);
    TEST_ASSERT_FATAL(rc == 0);
    ble_br_pbap_pce_test_util_verify_tx_setpath("");

    /*** The controller is reset, as the server changes folder. */
    ble_br_hs_reset();
    ble_br_pbap_pce_test_util_verify_complete(BLE_HS_ENOTCONN);
    ble_br_pbap_pce_test_util_verify_disconnect();
    ble_br_pbap_pce_test_util_verify_no_event();

    /*** Nothing is left once the host starts again. */
    ble_br_test_util_init();
    rc = ble_br_pbap_pce_connect(2);
    TEST_ASSERT(rc == BLE_HS_ENOTSUP);

    ble_br_pbap_pce_test_util_init_connected();
    ble_br_pbap_pce_test_util_pull_listing("");

    ble_hs_test_util_assert_mbufs_freed(NULL);
}

TEST_CASE_SELF(ble_br_pbap_pce_test_disconnect)
{
    int rc;

    /*** The server is told, then the link is closed. */
    ble_br_pbap_pce_test_util_init_folder("telecom");

    rc = ble_br_pbap_pce_disconnect(2);
    TEST_ASSERT(rc == 0);
    ble_br_pbap_pce_test_util_verify_tx(ble_br_pbap_pce_test_disconnect_req,
                                        sizeof ble_br_pbap_pce_test_disconnect_req);
    ble_br_test_util_verify_tx_none();
    ble_br_pbap_pce_test_util_verify_no_event();

    rc = ble_br_pbap_pce_disconnect(2);
    TEST_ASSERT(rc == BLE_HS_EALREADY);
    rc = ble_br_pbap_pce_pull_phonebook(2, "telecom/pb.vcf", NULL);
    TEST_ASSERT(rc == BLE_HS_ENOTCONN);
    rc = ble_br_pbap_pce_connect(2);
    TEST_ASSERT(rc == BLE_HS_EALREADY);

    ble_br_pbap_pce_test_util_rx_rsp(BLE_BR_PBAP_PCE_TEST_RSP_SUCCESS, NULL, 0);
    ble_br_pbap_pce_test_util_verify_disconnect_reason(0);
    ble_br_pbap_pce_test_util_verify_no_event();
    ble_br_pbap_pce_test_util_verify_tx_close();

    rc = ble_br_pbap_pce_disconnect(2);
    TEST_ASSERT(rc == BLE_HS_ENOTCONN);

    /*** The server is in its root folder on the next session. */
    ble_br_pbap_pce_test_util_connect();
    rc = ble_br_pbap_pce_pull_vcard_listing(2, "telecom", NULL);
    TEST_ASSERT_FATAL(rc == 0);
    ble_br_pbap_pce_test_util_verify_tx_setpath("");
    ble_br_pbap_pce_test_util_rx_rsp(BLE_BR_PBAP_PCE_TEST_RSP_NOT_FOUND, NULL, 0);
    ble_br_pbap_pce_test_util_verify_complete(BLE_HS_ENOENT);

    /*** The server does not answer. */
    rc = ble_br_pbap_pce_disconnect(2);
    TEST_ASSERT(rc == 0);
    ble_br_pbap_pce_test_util_verify_tx(ble_br_pbap_pce_test_disconnect_req,
                                        sizeof ble_br_pbap_pce_test_disconnect_req);

    ble_br_test_util_time_advance(
        ble_npl_time_ms_to_ticks32(BLE_BR_PBAP_PCE_TEST_RSP_TIMEOUT_MS));
    ble_br_pbap_pce_test_util_verify_disconnect_reason(0);
    ble_br_pbap_pce_test_util_verify_no_event();
    ble_br_pbap_pce_test_util_verify_tx_close();

    /*** In the middle of an object: the link is closed at once. */
    ble_br_pbap_pce_test_util_init_connected();

    rc = ble_br_pbap_pce_pull_phonebook(2, "telecom/pb.vcf", NULL);
    TEST_ASSERT_FATAL(rc == 0);
    ble_br_test_util_tx_queue_clear();

    rc = ble_br_pbap_pce_disconnect(2);
    TEST_ASSERT(rc == 0);
    ble_br_pbap_pce_test_util_verify_complete(BLE_HS_EPREEMPTED);
    ble_br_pbap_pce_test_util_verify_disconnect_reason(0);
    ble_br_pbap_pce_test_util_verify_no_event();
    ble_br_pbap_pce_test_util_verify_tx_close();

    /*** From the callback that gets a piece of the object, which has
     * another piece in the same response.
     */
    ble_br_pbap_pce_test_util_init_connected();

    rc = ble_br_pbap_pce_pull_phonebook(2, "telecom/pb.vcf", NULL);
    TEST_ASSERT_FATAL(rc == 0);
    ble_br_test_util_tx_queue_clear();

    ble_br_pbap_pce_test_data_disconnect = 1;
    ble_br_pbap_pce_test_util_rx_rsp(BLE_BR_PBAP_PCE_TEST_RSP_CONTINUE,
                                     "\x48\x00\x05"
                                     "ab"
                                     "\x48\x00\x05"
                                     "cd",
                                     10);
    ble_br_pbap_pce_test_util_verify_data("ab");
    ble_br_pbap_pce_test_util_verify_complete(BLE_HS_EPREEMPTED);
    ble_br_pbap_pce_test_util_verify_disconnect();
    ble_br_pbap_pce_test_util_verify_no_event();
    ble_br_pbap_pce_test_util_verify_tx_close();

    ble_br_pbap_pce_test_util_verify_no_timer();
    ble_hs_test_util_assert_mbufs_freed(NULL);
}

TEST_CASE_SELF(ble_br_pbap_pce_test_callbacks)
{
    int rc;

    /*** An operation started as the application is told the connection is
     * up.
     */
    ble_br_pbap_pce_test_util_init(1);
    ble_br_pbap_pce_test_act[BLE_BR_PBAP_PCE_EVENT_CONNECT] =
        BLE_BR_PBAP_PCE_TEST_ACT_PULL;

    rc = ble_br_pbap_pce_connect(2);
    TEST_ASSERT_FATAL(rc == 0);
    ble_br_pbap_pce_test_util_open();
    ble_br_pbap_pce_test_util_rx(ble_br_pbap_pce_test_connect_rsp,
                                 sizeof ble_br_pbap_pce_test_connect_rsp);
    ble_br_pbap_pce_test_util_verify_connect(0);
    ble_br_pbap_pce_test_util_verify_no_event();
    TEST_ASSERT(ble_br_pbap_pce_test_act_rc[BLE_BR_PBAP_PCE_EVENT_CONNECT] == 0);
    ble_br_pbap_pce_test_util_verify_tx_get("", "x-bt/vcard-listing",
                                            ble_br_pbap_pce_test_params_all,
                                            sizeof ble_br_pbap_pce_test_params_all);

    /*** Another one as it gets a piece of the object: one at a time. */
    ble_br_pbap_pce_test_act[BLE_BR_PBAP_PCE_EVENT_DATA] =
        BLE_BR_PBAP_PCE_TEST_ACT_PULL;
    ble_br_pbap_pce_test_util_rx_body(BLE_BR_PBAP_PCE_TEST_RSP_CONTINUE, "ab");
    ble_br_pbap_pce_test_util_verify_data("ab");
    ble_br_pbap_pce_test_util_verify_no_event();
    TEST_ASSERT(ble_br_pbap_pce_test_act_rc[BLE_BR_PBAP_PCE_EVENT_DATA] == BLE_HS_EBUSY);
    ble_br_pbap_pce_test_util_verify_tx(ble_br_pbap_pce_test_get_next_req,
                                        sizeof ble_br_pbap_pce_test_get_next_req);
    ble_br_test_util_verify_tx_none();

    /* It is not paced, so that nothing waits for it to ask for more. */
    ble_br_pbap_pce_test_act[BLE_BR_PBAP_PCE_EVENT_DATA] =
        BLE_BR_PBAP_PCE_TEST_ACT_NEXT;
    ble_br_pbap_pce_test_util_rx_body(BLE_BR_PBAP_PCE_TEST_RSP_CONTINUE, "cd");
    ble_br_pbap_pce_test_util_verify_data("cd");
    TEST_ASSERT(ble_br_pbap_pce_test_act_rc[BLE_BR_PBAP_PCE_EVENT_DATA] ==
                BLE_HS_EALREADY);
    ble_br_pbap_pce_test_util_verify_tx(ble_br_pbap_pce_test_get_next_req,
                                        sizeof ble_br_pbap_pce_test_get_next_req);
    ble_br_test_util_verify_tx_none();

    /*** The next one as it is told the operation ended. */
    ble_br_pbap_pce_test_act[BLE_BR_PBAP_PCE_EVENT_COMPLETE] =
        BLE_BR_PBAP_PCE_TEST_ACT_PULL;
    ble_br_pbap_pce_test_util_rx_body(BLE_BR_PBAP_PCE_TEST_RSP_SUCCESS, "ef");
    ble_br_pbap_pce_test_util_verify_data("ef");
    ble_br_pbap_pce_test_util_verify_complete(0);
    ble_br_pbap_pce_test_util_verify_no_event();
    TEST_ASSERT(ble_br_pbap_pce_test_act_rc[BLE_BR_PBAP_PCE_EVENT_COMPLETE] == 0);
    ble_br_pbap_pce_test_util_verify_tx_get("", "x-bt/vcard-listing",
                                            ble_br_pbap_pce_test_params_all,
                                            sizeof ble_br_pbap_pce_test_params_all);

    /*** Nothing is left to stop by then. */
    ble_br_pbap_pce_test_act[BLE_BR_PBAP_PCE_EVENT_COMPLETE] =
        BLE_BR_PBAP_PCE_TEST_ACT_ABORT;
    ble_br_pbap_pce_test_util_rx_body(BLE_BR_PBAP_PCE_TEST_RSP_SUCCESS, "x");
    ble_br_pbap_pce_test_util_verify_data("x");
    ble_br_pbap_pce_test_util_verify_complete(0);
    ble_br_pbap_pce_test_util_verify_no_event();
    TEST_ASSERT(ble_br_pbap_pce_test_act_rc[BLE_BR_PBAP_PCE_EVENT_COMPLETE] ==
                BLE_HS_ENOENT);
    ble_br_test_util_verify_tx_none();

    /*** The connection is ended as the operation ends: the server is told. */
    ble_br_pbap_pce_test_util_pull_listing("");
    ble_br_pbap_pce_test_act[BLE_BR_PBAP_PCE_EVENT_COMPLETE] =
        BLE_BR_PBAP_PCE_TEST_ACT_DISCONNECT;
    ble_br_pbap_pce_test_util_rx_body(BLE_BR_PBAP_PCE_TEST_RSP_SUCCESS, "x");
    ble_br_pbap_pce_test_util_verify_data("x");
    ble_br_pbap_pce_test_util_verify_complete(0);
    ble_br_pbap_pce_test_util_verify_no_event();
    TEST_ASSERT(ble_br_pbap_pce_test_act_rc[BLE_BR_PBAP_PCE_EVENT_COMPLETE] == 0);
    ble_br_pbap_pce_test_util_verify_tx(ble_br_pbap_pce_test_disconnect_req,
                                        sizeof ble_br_pbap_pce_test_disconnect_req);
    ble_br_test_util_verify_tx_none();

    ble_br_pbap_pce_test_util_rx_rsp(BLE_BR_PBAP_PCE_TEST_RSP_SUCCESS, NULL, 0);
    ble_br_pbap_pce_test_util_verify_disconnect_reason(0);
    ble_br_pbap_pce_test_util_verify_no_event();
    ble_br_pbap_pce_test_util_verify_tx_close();

    /*** The connection is ended as it comes up. */
    ble_br_pbap_pce_test_act[BLE_BR_PBAP_PCE_EVENT_CONNECT] =
        BLE_BR_PBAP_PCE_TEST_ACT_DISCONNECT;
    rc = ble_br_pbap_pce_connect(2);
    TEST_ASSERT_FATAL(rc == 0);
    ble_br_pbap_pce_test_util_open();
    ble_br_pbap_pce_test_util_rx(ble_br_pbap_pce_test_connect_rsp,
                                 sizeof ble_br_pbap_pce_test_connect_rsp);
    ble_br_pbap_pce_test_util_verify_connect(0);
    ble_br_pbap_pce_test_util_verify_no_event();
    TEST_ASSERT(ble_br_pbap_pce_test_act_rc[BLE_BR_PBAP_PCE_EVENT_CONNECT] == 0);
    ble_br_pbap_pce_test_util_verify_tx(ble_br_pbap_pce_test_disconnect_req,
                                        sizeof ble_br_pbap_pce_test_disconnect_req);

    ble_br_pbap_pce_test_util_rx_rsp(BLE_BR_PBAP_PCE_TEST_RSP_SUCCESS, NULL, 0);
    ble_br_pbap_pce_test_util_verify_disconnect_reason(0);
    ble_br_pbap_pce_test_util_verify_no_event();
    ble_br_pbap_pce_test_util_verify_tx_close();

    ble_br_pbap_pce_test_util_verify_no_timer();
    ble_hs_test_util_assert_mbufs_freed(NULL);
}

TEST_CASE_SELF(ble_br_pbap_pce_test_close_order)
{
    int rc;

    /*** The server stops in the middle of an object: the application is
     * told the operation ended, then that the connection did, and can only
     * connect again once it was told both.
     */
    ble_br_pbap_pce_test_util_init_connected();

    rc = ble_br_pbap_pce_pull_phonebook(2, "telecom/pb.vcf", NULL);
    TEST_ASSERT_FATAL(rc == 0);
    ble_br_test_util_tx_queue_clear();

    ble_br_pbap_pce_test_act[BLE_BR_PBAP_PCE_EVENT_COMPLETE] =
        BLE_BR_PBAP_PCE_TEST_ACT_CONNECT;
    ble_br_pbap_pce_test_act[BLE_BR_PBAP_PCE_EVENT_DISCONNECT] =
        BLE_BR_PBAP_PCE_TEST_ACT_CONNECT;
    ble_br_test_util_time_advance(
        ble_npl_time_ms_to_ticks32(BLE_BR_PBAP_PCE_TEST_RSP_TIMEOUT_MS));

    ble_br_pbap_pce_test_util_verify_complete(BLE_HS_ETIMEOUT);
    ble_br_pbap_pce_test_util_verify_disconnect_reason(BLE_HS_ETIMEOUT);
    ble_br_pbap_pce_test_util_verify_no_event();
    TEST_ASSERT(ble_br_pbap_pce_test_act_rc[BLE_BR_PBAP_PCE_EVENT_COMPLETE] ==
                BLE_HS_EBUSY);
    TEST_ASSERT(ble_br_pbap_pce_test_act_rc[BLE_BR_PBAP_PCE_EVENT_DISCONNECT] == 0);

    /* The new connection is on its way, and is the one that is ended. */
    rc = ble_br_pbap_pce_connect(2);
    TEST_ASSERT(rc == BLE_HS_EALREADY);
    rc = ble_br_pbap_pce_pull_phonebook(2, "telecom/pb.vcf", NULL);
    TEST_ASSERT(rc == BLE_HS_ENOTCONN);
    rc = ble_br_pbap_pce_disconnect(2);
    TEST_ASSERT(rc == 0);
    ble_br_pbap_pce_test_util_verify_connect(BLE_HS_EDONE);
    ble_br_pbap_pce_test_util_verify_no_event();
    ble_br_test_util_tx_queue_clear();

    /*** The application ends the connection in the middle of an object. */
    ble_br_pbap_pce_test_util_init_connected();

    rc = ble_br_pbap_pce_pull_phonebook(2, "telecom/pb.vcf", NULL);
    TEST_ASSERT_FATAL(rc == 0);
    ble_br_test_util_tx_queue_clear();

    ble_br_pbap_pce_test_act[BLE_BR_PBAP_PCE_EVENT_COMPLETE] =
        BLE_BR_PBAP_PCE_TEST_ACT_DISCONNECT;
    ble_br_pbap_pce_test_act[BLE_BR_PBAP_PCE_EVENT_DISCONNECT] =
        BLE_BR_PBAP_PCE_TEST_ACT_DISCONNECT;
    rc = ble_br_pbap_pce_disconnect(2);
    TEST_ASSERT(rc == 0);

    ble_br_pbap_pce_test_util_verify_complete(BLE_HS_EPREEMPTED);
    ble_br_pbap_pce_test_util_verify_disconnect_reason(0);
    ble_br_pbap_pce_test_util_verify_no_event();
    TEST_ASSERT(ble_br_pbap_pce_test_act_rc[BLE_BR_PBAP_PCE_EVENT_COMPLETE] ==
                BLE_HS_ENOTCONN);
    TEST_ASSERT(ble_br_pbap_pce_test_act_rc[BLE_BR_PBAP_PCE_EVENT_DISCONNECT] ==
                BLE_HS_ENOTCONN);
    ble_br_pbap_pce_test_util_verify_tx_close();

    /*** The connection does not come up: the application can connect
     * again as it is told.
     */
    ble_br_pbap_pce_test_util_init(1);
    ble_br_pbap_pce_test_act[BLE_BR_PBAP_PCE_EVENT_CONNECT] =
        BLE_BR_PBAP_PCE_TEST_ACT_CONNECT;
    rc = ble_br_pbap_pce_connect(2);
    TEST_ASSERT_FATAL(rc == 0);
    ble_br_pbap_pce_test_util_sdp(0);

    ble_br_pbap_pce_test_util_verify_connect(BLE_HS_ENOENT);
    ble_br_pbap_pce_test_util_verify_no_event();
    TEST_ASSERT(ble_br_pbap_pce_test_act_rc[BLE_BR_PBAP_PCE_EVENT_CONNECT] == 0);

    ble_br_pbap_pce_test_util_open();
    ble_br_pbap_pce_test_util_rx(ble_br_pbap_pce_test_connect_rsp,
                                 sizeof ble_br_pbap_pce_test_connect_rsp);
    ble_br_pbap_pce_test_util_verify_connect(0);
    ble_br_pbap_pce_test_util_verify_no_event();

    ble_br_test_util_verify_tx_none();
    ble_hs_test_util_assert_mbufs_freed(NULL);
}

TEST_CASE_SELF(ble_br_pbap_pce_test_sdp_stale)
{
    int rc;

    /*** The application gives up as the service is searched for, and
     * connects again: the result of the first search, which finds no
     * service, is not the one the connection waits for.
     */
    ble_br_pbap_pce_test_util_init(1);

    rc = ble_br_pbap_pce_connect(2);
    TEST_ASSERT_FATAL(rc == 0);
    rc = ble_br_pbap_pce_disconnect(2);
    TEST_ASSERT(rc == 0);
    ble_br_pbap_pce_test_util_verify_connect(BLE_HS_EDONE);
    ble_br_pbap_pce_test_util_verify_no_event();

    rc = ble_br_pbap_pce_connect(2);
    TEST_ASSERT_FATAL(rc == 0);

    ble_br_pbap_pce_test_util_sdp(0);
    ble_br_pbap_pce_test_util_verify_no_event();
    rc = ble_br_pbap_pce_connect(2);
    TEST_ASSERT(rc == BLE_HS_EALREADY);

    /* The second one finds it. */
    ble_br_pbap_pce_test_util_open();
    ble_br_pbap_pce_test_util_rx(ble_br_pbap_pce_test_connect_rsp,
                                 sizeof ble_br_pbap_pce_test_connect_rsp);
    ble_br_pbap_pce_test_util_verify_connect(0);
    ble_br_pbap_pce_test_util_verify_no_event();

    /*** A result with no connection to take it. */
    ble_br_pbap_pce_test_util_init(1);

    rc = ble_br_pbap_pce_connect(2);
    TEST_ASSERT_FATAL(rc == 0);
    rc = ble_br_pbap_pce_disconnect(2);
    TEST_ASSERT(rc == 0);
    ble_br_pbap_pce_test_util_verify_connect(BLE_HS_EDONE);

    ble_br_pbap_pce_test_util_sdp(BLE_BR_PBAP_PCE_TEST_CHANNEL);
    ble_br_pbap_pce_test_util_verify_no_event();

    ble_br_pbap_pce_test_util_verify_no_timer();
    ble_br_test_util_verify_tx_none();
    ble_hs_test_util_assert_mbufs_freed(NULL);
}

TEST_CASE_SELF(ble_br_pbap_pce_test_flow_control)
{
    /* 12 entries. */
    static const uint8_t rsp_size[] = {
        0x4c, 0x00, 0x07, 0x08, 0x02, 0x00, 0x0c,
    };
    int rc;

    ble_br_pbap_pce_test_util_init_connected();

    /*** The application asks for each piece of an object: the server is
     * not asked for the next one, and is given no time limit, until it
     * does.
     */
    rc = ble_br_pbap_pce_set_flow_control(2, true);
    TEST_ASSERT(rc == 0);

    rc = ble_br_pbap_pce_pull_phonebook(2, "telecom/pb.vcf", NULL);
    TEST_ASSERT_FATAL(rc == 0);
    ble_br_test_util_tx_queue_clear();

    rc = ble_br_pbap_pce_set_flow_control(2, false);
    TEST_ASSERT(rc == BLE_HS_EBUSY);
    rc = ble_br_pbap_pce_next(2);
    TEST_ASSERT(rc == BLE_HS_EALREADY);

    ble_br_pbap_pce_test_util_rx_body(BLE_BR_PBAP_PCE_TEST_RSP_CONTINUE, "ab");
    ble_br_pbap_pce_test_util_verify_data("ab");
    ble_br_pbap_pce_test_util_verify_no_event();
    ble_br_test_util_verify_tx_none();

    ble_br_pbap_pce_test_util_verify_no_timer();
    ble_br_test_util_verify_tx_none();
    rc = ble_br_pbap_pce_pull_phonebook(2, "telecom/pb.vcf", NULL);
    TEST_ASSERT(rc == BLE_HS_EBUSY);

    rc = ble_br_pbap_pce_next(2);
    TEST_ASSERT(rc == 0);
    ble_br_pbap_pce_test_util_verify_tx(ble_br_pbap_pce_test_get_next_req,
                                        sizeof ble_br_pbap_pce_test_get_next_req);
    ble_br_test_util_verify_tx_none();
    ble_br_pbap_pce_test_util_verify_no_event();
    rc = ble_br_pbap_pce_next(2);
    TEST_ASSERT(rc == BLE_HS_EALREADY);

    /*** Two pieces in a response: one at a time too. */
    ble_br_pbap_pce_test_util_rx_rsp(BLE_BR_PBAP_PCE_TEST_RSP_CONTINUE,
                                     "\x48\x00\x05"
                                     "cd"
                                     "\x48\x00\x05"
                                     "ef",
                                     10);
    ble_br_pbap_pce_test_util_verify_data("cd");
    ble_br_pbap_pce_test_util_verify_no_event();

    rc = ble_br_pbap_pce_next(2);
    TEST_ASSERT(rc == 0);
    ble_br_pbap_pce_test_util_verify_data("ef");
    ble_br_pbap_pce_test_util_verify_no_event();
    ble_br_test_util_verify_tx_none();

    rc = ble_br_pbap_pce_next(2);
    TEST_ASSERT(rc == 0);
    ble_br_pbap_pce_test_util_verify_tx(ble_br_pbap_pce_test_get_next_req,
                                        sizeof ble_br_pbap_pce_test_get_next_req);
    ble_br_test_util_verify_tx_none();

    /*** A response with no piece has nothing to wait for. */
    ble_br_pbap_pce_test_util_rx_rsp(BLE_BR_PBAP_PCE_TEST_RSP_CONTINUE,
                                     rsp_size, sizeof rsp_size);
    ble_br_pbap_pce_test_util_verify_no_event();
    ble_br_pbap_pce_test_util_verify_tx(ble_br_pbap_pce_test_get_next_req,
                                        sizeof ble_br_pbap_pce_test_get_next_req);
    ble_br_test_util_verify_tx_none();

    /*** The operation ends once the application took the last piece. */
    ble_br_pbap_pce_test_util_rx_body(BLE_BR_PBAP_PCE_TEST_RSP_SUCCESS, "gh");
    ble_br_pbap_pce_test_util_verify_data("gh");
    ble_br_pbap_pce_test_util_verify_no_event();
    rc = ble_br_pbap_pce_pull_phonebook(2, "telecom/pb.vcf", NULL);
    TEST_ASSERT(rc == BLE_HS_EBUSY);

    rc = ble_br_pbap_pce_next(2);
    TEST_ASSERT(rc == 0);
    ble_br_pbap_pce_test_util_verify_complete_values(
        0, BLE_BR_PBAP_PCE_COMPLETE_F_PHONEBOOK_SIZE, 12, 0);
    ble_br_pbap_pce_test_util_verify_no_event();
    ble_br_test_util_verify_tx_none();
    rc = ble_br_pbap_pce_next(2);
    TEST_ASSERT(rc == BLE_HS_EALREADY);

    /*** The application asks for the next piece from its callback. */
    rc = ble_br_pbap_pce_pull_phonebook(2, "telecom/pb.vcf", NULL);
    TEST_ASSERT_FATAL(rc == 0);
    ble_br_test_util_tx_queue_clear();

    ble_br_pbap_pce_test_act[BLE_BR_PBAP_PCE_EVENT_DATA] =
        BLE_BR_PBAP_PCE_TEST_ACT_NEXT;
    ble_br_pbap_pce_test_util_rx_body(BLE_BR_PBAP_PCE_TEST_RSP_CONTINUE, "ab");
    ble_br_pbap_pce_test_util_verify_data("ab");
    ble_br_pbap_pce_test_util_verify_no_event();
    TEST_ASSERT(ble_br_pbap_pce_test_act_rc[BLE_BR_PBAP_PCE_EVENT_DATA] == 0);
    ble_br_pbap_pce_test_util_verify_tx(ble_br_pbap_pce_test_get_next_req,
                                        sizeof ble_br_pbap_pce_test_get_next_req);
    ble_br_test_util_verify_tx_none();
    rc = ble_br_pbap_pce_next(2);
    TEST_ASSERT(rc == BLE_HS_EALREADY);

    ble_br_pbap_pce_test_act[BLE_BR_PBAP_PCE_EVENT_DATA] =
        BLE_BR_PBAP_PCE_TEST_ACT_NEXT;
    ble_br_pbap_pce_test_util_rx_body(BLE_BR_PBAP_PCE_TEST_RSP_SUCCESS, "cd");
    ble_br_pbap_pce_test_util_verify_data("cd");
    ble_br_pbap_pce_test_util_verify_complete(0);
    ble_br_pbap_pce_test_util_verify_no_event();
    ble_br_test_util_verify_tx_none();

    /*** The application stops the object it holds a piece of: the server
     * is told at once.
     */
    rc = ble_br_pbap_pce_pull_phonebook(2, "telecom/pb.vcf", NULL);
    TEST_ASSERT_FATAL(rc == 0);
    ble_br_test_util_tx_queue_clear();
    ble_br_pbap_pce_test_util_rx_body(BLE_BR_PBAP_PCE_TEST_RSP_CONTINUE, "ab");
    ble_br_pbap_pce_test_util_verify_data("ab");

    rc = ble_br_pbap_pce_abort(2);
    TEST_ASSERT(rc == 0);
    ble_br_pbap_pce_test_util_verify_tx(ble_br_pbap_pce_test_abort_req,
                                        sizeof ble_br_pbap_pce_test_abort_req);
    ble_br_test_util_verify_tx_none();
    ble_br_pbap_pce_test_util_verify_no_event();
    rc = ble_br_pbap_pce_next(2);
    TEST_ASSERT(rc == BLE_HS_EALREADY);

    ble_br_pbap_pce_test_util_rx_rsp(BLE_BR_PBAP_PCE_TEST_RSP_SUCCESS, NULL, 0);
    ble_br_pbap_pce_test_util_verify_complete(BLE_HS_EPREEMPTED);
    ble_br_pbap_pce_test_util_verify_no_event();

    /* From the callback that gets the piece. */
    rc = ble_br_pbap_pce_pull_phonebook(2, "telecom/pb.vcf", NULL);
    TEST_ASSERT_FATAL(rc == 0);
    ble_br_test_util_tx_queue_clear();

    ble_br_pbap_pce_test_data_abort = 1;
    ble_br_pbap_pce_test_util_rx_rsp(BLE_BR_PBAP_PCE_TEST_RSP_CONTINUE,
                                     "\x48\x00\x05"
                                     "ab"
                                     "\x48\x00\x05"
                                     "cd",
                                     10);
    ble_br_pbap_pce_test_util_verify_data("ab");
    ble_br_pbap_pce_test_util_verify_no_event();
    ble_br_pbap_pce_test_util_verify_tx(ble_br_pbap_pce_test_abort_req,
                                        sizeof ble_br_pbap_pce_test_abort_req);
    ble_br_test_util_verify_tx_none();

    ble_br_pbap_pce_test_util_rx_rsp(BLE_BR_PBAP_PCE_TEST_RSP_SUCCESS, NULL, 0);
    ble_br_pbap_pce_test_util_verify_complete(BLE_HS_EPREEMPTED);
    ble_br_pbap_pce_test_util_verify_no_event();

    /* The piece it holds is the last one: the server has nothing to be
     * told.
     */
    rc = ble_br_pbap_pce_pull_phonebook(2, "telecom/pb.vcf", NULL);
    TEST_ASSERT_FATAL(rc == 0);
    ble_br_test_util_tx_queue_clear();
    ble_br_pbap_pce_test_util_rx_body(BLE_BR_PBAP_PCE_TEST_RSP_SUCCESS, "ab");
    ble_br_pbap_pce_test_util_verify_data("ab");
    ble_br_pbap_pce_test_util_verify_no_event();

    rc = ble_br_pbap_pce_abort(2);
    TEST_ASSERT(rc == 0);
    ble_br_pbap_pce_test_util_verify_complete(BLE_HS_EPREEMPTED);
    ble_br_pbap_pce_test_util_verify_no_event();
    ble_br_test_util_verify_tx_none();

    /*** The application ends the connection as it holds the last piece:
     * the server is told, and the operation ends with the connection.
     */
    rc = ble_br_pbap_pce_pull_phonebook(2, "telecom/pb.vcf", NULL);
    TEST_ASSERT_FATAL(rc == 0);
    ble_br_test_util_tx_queue_clear();
    ble_br_pbap_pce_test_util_rx_body(BLE_BR_PBAP_PCE_TEST_RSP_SUCCESS, "ab");
    ble_br_pbap_pce_test_util_verify_data("ab");

    rc = ble_br_pbap_pce_disconnect(2);
    TEST_ASSERT(rc == 0);
    ble_br_pbap_pce_test_util_verify_tx(ble_br_pbap_pce_test_disconnect_req,
                                        sizeof ble_br_pbap_pce_test_disconnect_req);
    ble_br_pbap_pce_test_util_verify_no_event();
    rc = ble_br_pbap_pce_next(2);
    TEST_ASSERT(rc == BLE_HS_ENOTCONN);

    ble_br_pbap_pce_test_util_rx_rsp(BLE_BR_PBAP_PCE_TEST_RSP_SUCCESS, NULL, 0);
    ble_br_pbap_pce_test_util_verify_complete(BLE_HS_EPREEMPTED);
    ble_br_pbap_pce_test_util_verify_disconnect_reason(0);
    ble_br_pbap_pce_test_util_verify_no_event();
    ble_br_pbap_pce_test_util_verify_tx_close();

    /*** The next connection is not paced. */
    ble_br_pbap_pce_test_util_connect();

    rc = ble_br_pbap_pce_pull_phonebook(2, "telecom/pb.vcf", NULL);
    TEST_ASSERT_FATAL(rc == 0);
    ble_br_test_util_tx_queue_clear();
    ble_br_pbap_pce_test_util_rx_body(BLE_BR_PBAP_PCE_TEST_RSP_CONTINUE, "ab");
    ble_br_pbap_pce_test_util_verify_data("ab");
    ble_br_pbap_pce_test_util_verify_tx(ble_br_pbap_pce_test_get_next_req,
                                        sizeof ble_br_pbap_pce_test_get_next_req);
    ble_br_pbap_pce_test_util_rx_body(BLE_BR_PBAP_PCE_TEST_RSP_SUCCESS, "cd");
    ble_br_pbap_pce_test_util_verify_data("cd");
    ble_br_pbap_pce_test_util_verify_complete(0);
    ble_br_pbap_pce_test_util_verify_no_event();

    /*** The application ends the connection as it holds a piece that is
     * not the last one: the link is closed at once.
     */
    rc = ble_br_pbap_pce_set_flow_control(2, true);
    TEST_ASSERT(rc == 0);
    rc = ble_br_pbap_pce_pull_phonebook(2, "telecom/pb.vcf", NULL);
    TEST_ASSERT_FATAL(rc == 0);
    ble_br_test_util_tx_queue_clear();
    ble_br_pbap_pce_test_util_rx_body(BLE_BR_PBAP_PCE_TEST_RSP_CONTINUE, "ab");
    ble_br_pbap_pce_test_util_verify_data("ab");
    ble_br_test_util_verify_tx_none();

    rc = ble_br_pbap_pce_disconnect(2);
    TEST_ASSERT(rc == 0);
    ble_br_pbap_pce_test_util_verify_complete(BLE_HS_EPREEMPTED);
    ble_br_pbap_pce_test_util_verify_disconnect_reason(0);
    ble_br_pbap_pce_test_util_verify_no_event();
    ble_br_pbap_pce_test_util_verify_tx_close();

    /*** The server sends more than it was asked for. */
    ble_br_pbap_pce_test_util_init_connected();
    rc = ble_br_pbap_pce_set_flow_control(2, true);
    TEST_ASSERT(rc == 0);
    rc = ble_br_pbap_pce_pull_phonebook(2, "telecom/pb.vcf", NULL);
    TEST_ASSERT_FATAL(rc == 0);
    ble_br_test_util_tx_queue_clear();
    ble_br_pbap_pce_test_util_rx_body(BLE_BR_PBAP_PCE_TEST_RSP_CONTINUE, "ab");
    ble_br_pbap_pce_test_util_verify_data("ab");

    ble_br_pbap_pce_test_util_rx_body(BLE_BR_PBAP_PCE_TEST_RSP_CONTINUE, "cd");
    ble_br_pbap_pce_test_util_verify_complete(BLE_HS_EBADDATA);
    ble_br_pbap_pce_test_util_verify_disconnect_reason(BLE_HS_EBADDATA);
    ble_br_pbap_pce_test_util_verify_no_event();
    ble_br_test_util_tx_queue_clear();

    /*** The choice can be made as the connection comes up. */
    ble_br_pbap_pce_test_util_init(1);
    rc = ble_br_pbap_pce_set_flow_control(2, true);
    TEST_ASSERT(rc == BLE_HS_ENOTCONN);
    rc = ble_br_pbap_pce_connect(2);
    TEST_ASSERT_FATAL(rc == 0);
    rc = ble_br_pbap_pce_set_flow_control(2, true);
    TEST_ASSERT(rc == 0);

    ble_br_pbap_pce_test_util_open();
    ble_br_pbap_pce_test_util_rx(ble_br_pbap_pce_test_connect_rsp,
                                 sizeof ble_br_pbap_pce_test_connect_rsp);
    ble_br_pbap_pce_test_util_verify_connect(0);

    ble_br_pbap_pce_test_util_pull_listing("");
    ble_br_pbap_pce_test_util_rx_body(BLE_BR_PBAP_PCE_TEST_RSP_CONTINUE, "ab");
    ble_br_pbap_pce_test_util_verify_data("ab");
    ble_br_pbap_pce_test_util_verify_no_event();
    ble_br_test_util_verify_tx_none();

    ble_hs_test_util_assert_mbufs_freed(NULL);
}

#if MYNEWT_VAL(BLE_BREDR_HFP_HF)
static int ble_br_pbap_pce_test_hfp_connected;
static int ble_br_pbap_pce_test_hfp_ring_cnt;
static int ble_br_pbap_pce_test_hfp_disconnected;

static void
ble_br_pbap_pce_test_hfp_cb(const struct ble_br_hfp_hf_event *event, void *arg)
{
    switch (event->type) {
    case BLE_BR_HFP_HF_EVENT_CONNECT:
        TEST_ASSERT(event->connect.status == 0);
        ble_br_pbap_pce_test_hfp_connected = 1;
        break;

    case BLE_BR_HFP_HF_EVENT_RING:
        ble_br_pbap_pce_test_hfp_ring_cnt++;
        break;

    case BLE_BR_HFP_HF_EVENT_DISCONNECT:
        ble_br_pbap_pce_test_hfp_disconnected = 1;
        break;

    default:
        break;
    }
}

TEST_CASE_SELF(ble_br_pbap_pce_test_hfp_hf)
{
    struct ble_br_test_util_link hfp_link;
    uint16_t len;
    int rc;
    int i;

    /* Both profiles fit with the default number of links. */
    TEST_ASSERT_FATAL(MYNEWT_VAL(BLE_BREDR_RFCOMM_MAX_DLCS) >= 2);

    ble_br_pbap_pce_test_util_init(1);

    ble_br_pbap_pce_test_hfp_connected = 0;
    ble_br_pbap_pce_test_hfp_ring_cnt = 0;
    ble_br_pbap_pce_test_hfp_disconnected = 0;

    ble_hs_test_util_hci_ack_set(
        ble_hs_hci_util_opcode_join(BLE_HCI_OGF_CTLR_BASEBAND, BLE_HCI_OCF_CB_WR_EIR),
        0);
    rc = ble_br_hfp_hf_init(ble_br_pbap_pce_test_hfp_cb, NULL);
    TEST_ASSERT_FATAL(rc == 0);
    ble_hs_test_util_hci_out_clear();

    /*** The peer starts a session and opens a link to the Hands-Free
     * service, which the service level connection is set up on.
     */
    hfp_link.chan = &ble_br_pbap_pce_test_chan;
    hfp_link.dlci = MYNEWT_VAL(BLE_BREDR_HFP_HF_RFCOMM_CHANNEL) << 1;
    hfp_link.cr = 0;
    hfp_link.rx_cnt = 0;

    ble_br_test_util_rfcomm_rx_session(&ble_br_pbap_pce_test_chan, 2);
    ble_br_test_util_rfcomm_rx_open(&ble_br_pbap_pce_test_chan, hfp_link.dlci, 7);
    ble_br_test_util_rfcomm_link_rx_credits(&hfp_link, 100);

    /* Each command gets accepted; the last one comes once connected. */
    for (i = 0; i < 8 && !ble_br_pbap_pce_test_hfp_connected; i++) {
        ble_br_test_util_rfcomm_verify_tx(
            &ble_br_pbap_pce_test_chan,
            BLE_BR_TEST_UTIL_RFCOMM_ADDR(hfp_link.dlci, 0),
            BLE_BR_TEST_UTIL_RFCOMM_UIH, -1, &len);
        ble_br_test_util_rfcomm_link_rx(&hfp_link, "\r\nOK\r\n", 6);
    }
    TEST_ASSERT_FATAL(ble_br_pbap_pce_test_hfp_connected);
    ble_br_test_util_rfcomm_link_verify_tx(&hfp_link, "AT+CLIP=1\r", 10);
    ble_br_test_util_rfcomm_link_rx(&hfp_link, "\r\nOK\r\n", 6);
    ble_br_test_util_verify_tx_none();

    /*** The link to the phone book server is one more of the session,
     * which the peer started.
     */
    ble_br_pbap_pce_test_link.chan = &ble_br_pbap_pce_test_chan;
    ble_br_pbap_pce_test_link.dlci = BLE_BR_PBAP_PCE_TEST_DLCI | 1;
    ble_br_pbap_pce_test_link.cr = 0;
    ble_br_pbap_pce_test_link.rx_cnt = 0;

    rc = ble_br_pbap_pce_connect(2);
    TEST_ASSERT_FATAL(rc == 0);
    ble_br_pbap_pce_test_util_sdp(BLE_BR_PBAP_PCE_TEST_CHANNEL);

    ble_br_test_util_rfcomm_rx_accept_link(&ble_br_pbap_pce_test_chan,
                                           BLE_BR_PBAP_PCE_TEST_DLCI | 1, 7, 0);
    ble_br_pbap_pce_test_util_verify_tx(ble_br_pbap_pce_test_connect_req,
                                        sizeof ble_br_pbap_pce_test_connect_req);
    ble_br_test_util_verify_tx_none();

    /* A call comes in meanwhile. */
    ble_br_test_util_rfcomm_link_rx(&hfp_link, "\r\nRING\r\n", 8);
    TEST_ASSERT(ble_br_pbap_pce_test_hfp_ring_cnt == 1);
    ble_br_pbap_pce_test_util_verify_no_event();

    ble_br_pbap_pce_test_util_rx(ble_br_pbap_pce_test_connect_rsp,
                                 sizeof ble_br_pbap_pce_test_connect_rsp);
    ble_br_pbap_pce_test_util_verify_connect(0);

    /*** An object is pulled as the call is answered. */
    ble_br_pbap_pce_test_util_pull_listing("");

    rc = ble_br_hfp_hf_answer(2);
    TEST_ASSERT(rc == 0);
    ble_br_test_util_rfcomm_link_verify_tx(&hfp_link, "ATA\r", 4);

    ble_br_pbap_pce_test_util_rx_body(BLE_BR_PBAP_PCE_TEST_RSP_CONTINUE, "ab");
    ble_br_pbap_pce_test_util_verify_data("ab");
    ble_br_pbap_pce_test_util_verify_tx(ble_br_pbap_pce_test_get_next_req,
                                        sizeof ble_br_pbap_pce_test_get_next_req);

    ble_br_test_util_rfcomm_link_rx(&hfp_link, "\r\nOK\r\n", 6);
    ble_br_test_util_verify_tx_none();

    ble_br_pbap_pce_test_util_rx_body(BLE_BR_PBAP_PCE_TEST_RSP_SUCCESS, "cd");
    ble_br_pbap_pce_test_util_verify_data("cd");
    ble_br_pbap_pce_test_util_verify_complete(0);
    ble_br_pbap_pce_test_util_verify_no_event();

    /*** The link to the phone book server is closed; the session and the
     * other link stay.
     */
    rc = ble_br_pbap_pce_disconnect(2);
    TEST_ASSERT(rc == 0);
    ble_br_pbap_pce_test_util_verify_tx(ble_br_pbap_pce_test_disconnect_req,
                                        sizeof ble_br_pbap_pce_test_disconnect_req);
    ble_br_pbap_pce_test_util_rx_rsp(BLE_BR_PBAP_PCE_TEST_RSP_SUCCESS, NULL, 0);
    ble_br_pbap_pce_test_util_verify_disconnect();

    ble_br_test_util_rfcomm_verify_tx(
        &ble_br_pbap_pce_test_chan,
        BLE_BR_TEST_UTIL_RFCOMM_ADDR(BLE_BR_PBAP_PCE_TEST_DLCI | 1, 0),
        BLE_BR_TEST_UTIL_RFCOMM_DISC | BLE_BR_TEST_UTIL_RFCOMM_PF, -1, &len);
    ble_br_test_util_verify_tx_none();
    TEST_ASSERT(!ble_br_pbap_pce_test_hfp_disconnected);

    rc = ble_br_hfp_hf_hangup(2);
    TEST_ASSERT(rc == 0);
    ble_br_test_util_rfcomm_link_verify_tx(&hfp_link, "AT+CHUP\r", 8);
    ble_br_test_util_rfcomm_link_rx(&hfp_link, "\r\nOK\r\n", 6);

    /*** Both go with the connection. */
    ble_br_pbap_pce_test_link.rx_cnt = 0;
    rc = ble_br_pbap_pce_connect(2);
    TEST_ASSERT_FATAL(rc == 0);
    ble_br_pbap_pce_test_util_sdp(BLE_BR_PBAP_PCE_TEST_CHANNEL);
    ble_br_test_util_rfcomm_rx_accept_link(&ble_br_pbap_pce_test_chan,
                                           BLE_BR_PBAP_PCE_TEST_DLCI | 1, 7, 0);
    ble_br_test_util_tx_queue_clear();
    ble_br_pbap_pce_test_util_rx(ble_br_pbap_pce_test_connect_rsp,
                                 sizeof ble_br_pbap_pce_test_connect_rsp);
    ble_br_pbap_pce_test_util_verify_connect(0);
    ble_br_pbap_pce_test_util_pull_listing("");

    ble_hs_test_util_hci_rx_disconn_complete_event(2, 0, BLE_ERR_CONN_SPVN_TMO);
    ble_br_pbap_pce_test_util_verify_complete(BLE_HS_ENOTCONN);
    ble_br_pbap_pce_test_util_verify_disconnect();
    ble_br_pbap_pce_test_util_verify_no_event();
    TEST_ASSERT(ble_br_pbap_pce_test_hfp_disconnected);

    ble_br_test_util_verify_tx_none();
    ble_hs_test_util_assert_mbufs_freed(NULL);
}
#endif

TEST_CASE_SELF(ble_br_pbap_pce_test_connect_features)
{
    int rc;

    /*** A server that tells its features, on RFCOMM only, is told the ones
     *   of the client: download and browsing.
     */
    ble_br_pbap_pce_test_util_init(1);

    ble_br_pbap_pce_test_link.chan = &ble_br_pbap_pce_test_chan;
    ble_br_pbap_pce_test_link.dlci = BLE_BR_PBAP_PCE_TEST_DLCI;
    ble_br_pbap_pce_test_link.cr = 1;
    ble_br_pbap_pce_test_link.rx_cnt = 0;

    rc = ble_br_pbap_pce_connect(2);
    TEST_ASSERT_FATAL(rc == 0);
    ble_br_pbap_pce_test_util_sdp_service(BLE_BR_PBAP_PCE_TEST_CHANNEL, 0, 1);

    ble_br_test_util_rfcomm_rx_accept(&ble_br_pbap_pce_test_chan, 2,
                                      BLE_BR_PBAP_PCE_TEST_DLCI, 7);
    ble_br_test_util_rfcomm_link_rx_credits(&ble_br_pbap_pce_test_link, 100);
    ble_br_pbap_pce_test_util_verify_tx(ble_br_pbap_pce_test_connect_req_features,
                                        sizeof ble_br_pbap_pce_test_connect_req_features);
    ble_br_test_util_verify_tx_none();

    ble_br_pbap_pce_test_util_rx(ble_br_pbap_pce_test_connect_rsp,
                                 sizeof ble_br_pbap_pce_test_connect_rsp);
    ble_br_pbap_pce_test_util_verify_connect(0);
    ble_br_pbap_pce_test_util_verify_no_event();

    /* Requests over RFCOMM do not ask for the single response mode. */
    ble_br_pbap_pce_test_util_pull_listing("");

    /*** The next server tells none: it is not told any. */
    ble_br_pbap_pce_test_util_init_connected();

    ble_br_test_util_verify_tx_none();
    ble_hs_test_util_assert_mbufs_freed(NULL);
}

#if MYNEWT_VAL(BLE_BREDR_L2CAP_ERTM)

/* Where the service of the peer is over L2CAP. */
#define BLE_BR_PBAP_PCE_TEST_PSM 0x1005

static struct ble_br_test_util_ertm ble_br_pbap_pce_test_ertm;

/**
 * Receives a packet of the server over L2CAP.
 */
static void
ble_br_pbap_pce_test_util_l2cap_rx(const void *data, uint16_t len)
{
    ble_br_test_util_ertm_rx_sdu(&ble_br_pbap_pce_test_ertm, data, len);
}

/**
 * Verifies the host acknowledged what it got over L2CAP, with nothing to
 * send.
 */
static void
ble_br_pbap_pce_test_util_l2cap_verify_ack(void)
{
    ble_br_test_util_ertm_verify_tx_sframe(&ble_br_pbap_pce_test_ertm,
                                           BLE_BR_TEST_UTIL_ERTM_RR,
                                           ble_br_pbap_pce_test_ertm.tx_seq, 0, 0);
    ble_br_test_util_verify_tx_none();
}

static void
ble_br_pbap_pce_test_util_l2cap_verify_tx(const void *data, uint16_t len)
{
    const uint8_t *sdu;
    uint16_t sdu_len;

    sdu = ble_br_test_util_ertm_verify_tx_sdu(&ble_br_pbap_pce_test_ertm, &sdu_len);
    TEST_ASSERT_FATAL(sdu_len == len);
    TEST_ASSERT(memcmp(sdu, data, len) == 0);
    ble_br_test_util_verify_tx_none();
}

/**
 * Receives a response that carries a piece of an object over L2CAP.
 *
 * @param srm                   Whether the server enables the single
 *                                  response mode.
 */
static void
ble_br_pbap_pce_test_util_l2cap_rx_body(uint8_t code, int srm, const char *str)
{
    uint8_t pkt[BLE_BR_PBAP_PCE_TEST_PKT_MAX];
    uint16_t len;
    uint16_t off;

    len = strlen(str);
    TEST_ASSERT_FATAL(3 + 2 + 3 + len <= (int)sizeof pkt);

    pkt[0] = code;
    off = 3;
    if (srm) {
        pkt[off++] = 0x97;
        pkt[off++] = 0x01;
    }
    pkt[off] = code == BLE_BR_PBAP_PCE_TEST_RSP_SUCCESS ? 0x49 : 0x48;
    put_be16(pkt + off + 1, 3 + len);
    memcpy(pkt + off + 3, str, len);
    off += 3 + len;
    put_be16(pkt + 1, off);

    ble_br_pbap_pce_test_util_l2cap_rx(pkt, off);
}

/**
 * Verifies the host asked for an object over L2CAP, in the single response
 * mode.
 */
static void
ble_br_pbap_pce_test_util_l2cap_verify_tx_get(const char *name, const char *type,
                                              const uint8_t *params, uint8_t params_len)
{
    uint8_t pkt[BLE_BR_PBAP_PCE_TEST_PKT_MAX];
    uint16_t len;

    len = ble_br_pbap_pce_test_util_make_get(pkt, 1, name, type, params, params_len);
    ble_br_pbap_pce_test_util_l2cap_verify_tx(pkt, len);
}

/**
 * Has the peer accept the channel to its service the host just asked for,
 * on which the host asks for a session.
 *
 * @param info                  Whether the host has to ask for the features
 *                                  of the L2CAP of the peer first.
 * @param has_features          Whether the server told its features.
 */
static void
ble_br_pbap_pce_test_util_l2cap_accept(int info, int has_features)
{
    struct ble_br_test_util_ertm_cfg cfg = {
        .tx_window = 4,
        .max_transmit = 3,
        .mps = 672,
        .info = info,
    };
    struct ble_br_test_util_chan chan;

    ble_br_test_util_l2cap_rx_conn_rsp(&chan, 2, BLE_BR_PBAP_PCE_TEST_PSM, 0x0080);
    ble_br_test_util_ertm_config(&ble_br_pbap_pce_test_ertm, &chan, &cfg, 0);

    if (has_features) {
        ble_br_pbap_pce_test_util_l2cap_verify_tx(
            ble_br_pbap_pce_test_connect_req_features,
            sizeof ble_br_pbap_pce_test_connect_req_features);
    } else {
        ble_br_pbap_pce_test_util_l2cap_verify_tx(
            ble_br_pbap_pce_test_connect_req, sizeof ble_br_pbap_pce_test_connect_req);
    }
    ble_br_pbap_pce_test_util_verify_no_event();
}

/**
 * Verifies the connection to the server is up, over L2CAP.
 */
static void
ble_br_pbap_pce_test_util_l2cap_verify_connect(void)
{
    const struct ble_br_pbap_pce_test_event *entry;

    entry = ble_br_pbap_pce_test_util_event_next();
    TEST_ASSERT(entry->event.type == BLE_BR_PBAP_PCE_EVENT_CONNECT);
    TEST_ASSERT(entry->event.connect.status == 0);
    TEST_ASSERT(entry->event.connect.transport == BLE_BR_PBAP_PCE_TRANSPORT_L2CAP);
    ble_br_pbap_pce_test_util_verify_no_event();
}

/**
 * Has the host connect over L2CAP to a server that tells its features.
 *
 * @param info                  Whether the host has to ask for the features
 *                                  of the L2CAP of the peer first.
 */
static void
ble_br_pbap_pce_test_util_l2cap_connect(int info)
{
    int rc;

    rc = ble_br_pbap_pce_connect(2);
    TEST_ASSERT_FATAL(rc == 0);

    ble_br_pbap_pce_test_util_sdp_service(BLE_BR_PBAP_PCE_TEST_CHANNEL,
                                          BLE_BR_PBAP_PCE_TEST_PSM, 1);
    ble_br_pbap_pce_test_util_l2cap_accept(info, 1);

    ble_br_pbap_pce_test_util_l2cap_rx(ble_br_pbap_pce_test_connect_rsp,
                                       sizeof ble_br_pbap_pce_test_connect_rsp);
    ble_br_pbap_pce_test_util_l2cap_verify_ack();
    ble_br_pbap_pce_test_util_l2cap_verify_connect();
}

static void
ble_br_pbap_pce_test_util_l2cap_init_connected(void)
{
    ble_br_pbap_pce_test_util_init(1);
    ble_br_pbap_pce_test_util_l2cap_connect(1);
}

/**
 * Has the host ask for a phone book over L2CAP, of which the server sends
 * the first bytes: it goes on with no request for more.
 */
static void
ble_br_pbap_pce_test_util_l2cap_pull_start(void)
{
    /* All the attributes of vCard 2.1, and all the entries. */
    static const uint8_t params_all[] = {
        0x06, 0x08, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x07,
        0x01, 0x00, 0x04, 0x02, 0xff, 0xff, 0x05, 0x02, 0x00, 0x00,
    };
    int rc;

    rc = ble_br_pbap_pce_pull_phonebook(2, "telecom/pb.vcf", NULL);
    TEST_ASSERT_FATAL(rc == 0);
    ble_br_pbap_pce_test_util_l2cap_verify_tx_get(
        "telecom/pb.vcf", "x-bt/phonebook", params_all, sizeof params_all);
    ble_br_pbap_pce_test_util_verify_no_event();

    ble_br_pbap_pce_test_util_l2cap_rx_body(BLE_BR_PBAP_PCE_TEST_RSP_CONTINUE, 1, "ab");
    ble_br_pbap_pce_test_util_l2cap_verify_ack();
    ble_br_pbap_pce_test_util_verify_data("ab");
    ble_br_pbap_pce_test_util_verify_no_event();
}

TEST_CASE_SELF(ble_br_pbap_pce_test_l2cap_connect)
{
    int rc;

    /*** A server on L2CAP that tells its features: the session goes over
     *   L2CAP, and the server is told the features of the client.
     */
    ble_br_pbap_pce_test_util_l2cap_init_connected();

    rc = ble_br_pbap_pce_connect(2);
    TEST_ASSERT(rc == BLE_HS_EALREADY);

    /* The server is told the session ends, then the channel is closed. */
    rc = ble_br_pbap_pce_disconnect(2);
    TEST_ASSERT(rc == 0);
    ble_br_pbap_pce_test_util_l2cap_verify_tx(ble_br_pbap_pce_test_disconnect_req,
                                              sizeof ble_br_pbap_pce_test_disconnect_req);
    ble_br_pbap_pce_test_util_verify_no_event();

    ble_br_pbap_pce_test_util_l2cap_rx("\xa0\x00\x03", 3);
    ble_br_pbap_pce_test_util_verify_disconnect();
    ble_br_pbap_pce_test_util_verify_no_event();
    ble_br_test_util_l2cap_verify_tx_disconnect(&ble_br_pbap_pce_test_ertm.chan);
    ble_br_test_util_verify_tx_none();
    ble_br_pbap_pce_test_util_verify_no_timer();

    /*** One on L2CAP that tells no features is told none. */
    rc = ble_br_pbap_pce_connect(2);
    TEST_ASSERT_FATAL(rc == 0);
    ble_br_pbap_pce_test_util_sdp_service(BLE_BR_PBAP_PCE_TEST_CHANNEL,
                                          BLE_BR_PBAP_PCE_TEST_PSM, 0);
    ble_br_pbap_pce_test_util_l2cap_accept(0, 0);

    ble_br_pbap_pce_test_util_l2cap_rx(ble_br_pbap_pce_test_connect_rsp,
                                       sizeof ble_br_pbap_pce_test_connect_rsp);
    ble_br_pbap_pce_test_util_l2cap_verify_ack();
    ble_br_pbap_pce_test_util_l2cap_verify_connect();

    /* The channel is closed at once if the server cannot be told. */
    rc = ble_br_pbap_pce_pull_phonebook(2, "telecom/pb.vcf", NULL);
    TEST_ASSERT_FATAL(rc == 0);
    ble_br_test_util_tx_queue_clear();

    rc = ble_br_pbap_pce_disconnect(2);
    TEST_ASSERT(rc == 0);
    ble_br_test_util_l2cap_verify_tx_disconnect(&ble_br_pbap_pce_test_ertm.chan);
    ble_br_pbap_pce_test_util_verify_complete(BLE_HS_EPREEMPTED);
    ble_br_pbap_pce_test_util_verify_disconnect();
    ble_br_pbap_pce_test_util_verify_no_event();

    /*** One on L2CAP only. */
    rc = ble_br_pbap_pce_connect(2);
    TEST_ASSERT_FATAL(rc == 0);
    ble_br_pbap_pce_test_util_sdp_service(0, BLE_BR_PBAP_PCE_TEST_PSM, 1);
    ble_br_pbap_pce_test_util_l2cap_accept(0, 1);

    ble_br_pbap_pce_test_util_l2cap_rx(ble_br_pbap_pce_test_connect_rsp,
                                       sizeof ble_br_pbap_pce_test_connect_rsp);
    ble_br_pbap_pce_test_util_l2cap_verify_ack();
    ble_br_pbap_pce_test_util_l2cap_verify_connect();

    /*** One on RFCOMM only: the session goes over RFCOMM. */
    ble_br_pbap_pce_test_util_init_connected();

    /*** The peer has no such service. */
    ble_br_pbap_pce_test_util_init(1);
    rc = ble_br_pbap_pce_connect(2);
    TEST_ASSERT_FATAL(rc == 0);
    ble_br_pbap_pce_test_util_sdp_service(0, 0, 1);
    ble_br_pbap_pce_test_util_verify_connect(BLE_HS_ENOENT);
    ble_br_pbap_pce_test_util_verify_no_event();

    ble_br_test_util_verify_tx_none();
    ble_hs_test_util_assert_mbufs_freed(NULL);
}

/**
 * Has the peer accept the link to its service over RFCOMM the host just
 * asked for, and the session on it, which is told its features.
 */
static void
ble_br_pbap_pce_test_util_verify_rfcomm_fallback(void)
{
    ble_br_pbap_pce_test_link.chan = &ble_br_pbap_pce_test_chan;
    ble_br_pbap_pce_test_link.dlci = BLE_BR_PBAP_PCE_TEST_DLCI;
    ble_br_pbap_pce_test_link.cr = 1;
    ble_br_pbap_pce_test_link.rx_cnt = 0;

    ble_br_pbap_pce_test_util_verify_no_event();

    ble_br_test_util_rfcomm_rx_accept(&ble_br_pbap_pce_test_chan, 2,
                                      BLE_BR_PBAP_PCE_TEST_DLCI, 7);
    ble_br_test_util_rfcomm_link_rx_credits(&ble_br_pbap_pce_test_link, 100);
    ble_br_pbap_pce_test_util_verify_tx(ble_br_pbap_pce_test_connect_req_features,
                                        sizeof ble_br_pbap_pce_test_connect_req_features);
    ble_br_test_util_verify_tx_none();
    ble_br_pbap_pce_test_util_verify_no_event();

    ble_br_pbap_pce_test_util_rx(ble_br_pbap_pce_test_connect_rsp,
                                 sizeof ble_br_pbap_pce_test_connect_rsp);
    ble_br_pbap_pce_test_util_verify_connect(0);
    ble_br_pbap_pce_test_util_verify_no_event();

    /* Requests over RFCOMM do not ask for the single response mode. */
    ble_br_pbap_pce_test_util_pull_listing("");
}

TEST_CASE_SELF(ble_br_pbap_pce_test_l2cap_fallback)
{
    static const uint8_t forbidden[] = { 0xc3, 0x00, 0x07, 0x10,
                                         0x00, 0x04, 0x00 };
    static const struct ble_br_test_util_ertm_cfg small_cfg = {
        .tx_window = 4,
        .max_transmit = 3,
        .mps = 672,
        .mtu = 200,
        .info = 1,
    };
    static const uint16_t bad_psms[] = { 0x1004, 0x1105, 0x0005 };
    struct ble_br_test_util_chan chan;
    const uint8_t *cmd;
    uint8_t buf[8];
    uint8_t ident;
    int rc;
    int i;

    /*** The peer refuses the channel: the session goes over RFCOMM. */
    ble_br_pbap_pce_test_util_init(1);
    rc = ble_br_pbap_pce_connect(2);
    TEST_ASSERT_FATAL(rc == 0);
    ble_br_pbap_pce_test_util_sdp_service(BLE_BR_PBAP_PCE_TEST_CHANNEL,
                                          BLE_BR_PBAP_PCE_TEST_PSM, 1);

    cmd = ble_br_test_util_verify_tx_sig(2, BLE_BR_TEST_UTIL_SIG_CONN_REQ, &ident, 4);
    TEST_ASSERT(get_le16(cmd + 0) == BLE_BR_PBAP_PCE_TEST_PSM);
    put_le16(buf + 0, 0);
    put_le16(buf + 2, get_le16(cmd + 2));
    put_le16(buf + 4, 0x0002);
    put_le16(buf + 6, 0);
    ble_br_test_util_rx_sig(2, BLE_BR_TEST_UTIL_SIG_CONN_RSP, ident, buf, 8);

    ble_br_pbap_pce_test_util_verify_rfcomm_fallback();

    /*** The peer has no enhanced retransmission mode. */
    ble_br_pbap_pce_test_util_init(1);
    rc = ble_br_pbap_pce_connect(2);
    TEST_ASSERT_FATAL(rc == 0);
    ble_br_pbap_pce_test_util_sdp_service(BLE_BR_PBAP_PCE_TEST_CHANNEL,
                                          BLE_BR_PBAP_PCE_TEST_PSM, 1);

    ble_br_test_util_l2cap_rx_conn_rsp(&chan, 2, BLE_BR_PBAP_PCE_TEST_PSM, 0x0080);
    ble_br_test_util_l2cap_rx_info_rsp(2, 0x00000080);
    ble_br_test_util_l2cap_verify_tx_disconnect(&chan);

    ble_br_pbap_pce_test_util_verify_rfcomm_fallback();

    /*** The peer takes SDUs that are too small for a session. */
    ble_br_pbap_pce_test_util_init(1);
    rc = ble_br_pbap_pce_connect(2);
    TEST_ASSERT_FATAL(rc == 0);
    ble_br_pbap_pce_test_util_sdp_service(BLE_BR_PBAP_PCE_TEST_CHANNEL,
                                          BLE_BR_PBAP_PCE_TEST_PSM, 1);

    ble_br_test_util_l2cap_rx_conn_rsp(&chan, 2, BLE_BR_PBAP_PCE_TEST_PSM, 0x0080);
    ble_br_test_util_ertm_config(&ble_br_pbap_pce_test_ertm, &chan, &small_cfg, 0);
    ble_br_test_util_l2cap_verify_tx_disconnect(&chan);

    ble_br_pbap_pce_test_util_verify_rfcomm_fallback();

    /*** The PSM of the server is not one a service may have: even, with an
     *   odd upper byte, or a fixed one.
     */
    for (i = 0; i < 3; i++) {
        ble_br_pbap_pce_test_util_init(1);
        rc = ble_br_pbap_pce_connect(2);
        TEST_ASSERT_FATAL(rc == 0);
        ble_br_pbap_pce_test_util_sdp_service(BLE_BR_PBAP_PCE_TEST_CHANNEL,
                                              bad_psms[i], 1);

        ble_br_pbap_pce_test_util_verify_rfcomm_fallback();
    }

    /*** The server does not answer the request for a session over L2CAP:
     *   it got it, and is not asked again over RFCOMM.
     */
    ble_br_pbap_pce_test_util_init(1);
    rc = ble_br_pbap_pce_connect(2);
    TEST_ASSERT_FATAL(rc == 0);
    ble_br_pbap_pce_test_util_sdp_service(BLE_BR_PBAP_PCE_TEST_CHANNEL,
                                          BLE_BR_PBAP_PCE_TEST_PSM, 1);
    ble_br_pbap_pce_test_util_l2cap_accept(1, 1);

    ble_br_test_util_time_advance(
        ble_npl_time_ms_to_ticks32(BLE_BR_PBAP_PCE_TEST_CONNECT_TIMEOUT_MS));
    ble_br_test_util_l2cap_verify_tx_disconnect(&ble_br_pbap_pce_test_ertm.chan);
    ble_br_test_util_verify_tx_none();
    ble_br_pbap_pce_test_util_verify_connect(BLE_HS_ETIMEOUT);
    ble_br_pbap_pce_test_util_verify_no_event();

    /*** The peer closes the channel before the session is up. */
    ble_br_pbap_pce_test_util_init(1);
    rc = ble_br_pbap_pce_connect(2);
    TEST_ASSERT_FATAL(rc == 0);
    ble_br_pbap_pce_test_util_sdp_service(BLE_BR_PBAP_PCE_TEST_CHANNEL,
                                          BLE_BR_PBAP_PCE_TEST_PSM, 1);
    ble_br_pbap_pce_test_util_l2cap_accept(1, 1);

    put_le16(buf + 0, ble_br_pbap_pce_test_ertm.chan.our_cid);
    put_le16(buf + 2, ble_br_pbap_pce_test_ertm.chan.peer_cid);
    ble_br_test_util_rx_sig(2, BLE_BR_TEST_UTIL_SIG_DISCONN_REQ,
                            ble_br_test_util_next_ident(), buf, 4);
    ble_br_test_util_verify_tx_sig(2, BLE_BR_TEST_UTIL_SIG_DISCONN_RSP, &ident, 4);
    ble_br_test_util_verify_tx_none();
    ble_br_pbap_pce_test_util_verify_connect(BLE_HS_ENOTCONN);
    ble_br_pbap_pce_test_util_verify_no_event();

    /*** The connection is lost as the channel is opened: there is nothing
     *   to try RFCOMM on.
     */
    ble_br_pbap_pce_test_util_init(1);
    rc = ble_br_pbap_pce_connect(2);
    TEST_ASSERT_FATAL(rc == 0);
    ble_br_pbap_pce_test_util_sdp_service(BLE_BR_PBAP_PCE_TEST_CHANNEL,
                                          BLE_BR_PBAP_PCE_TEST_PSM, 1);
    ble_br_test_util_verify_tx_sig(2, BLE_BR_TEST_UTIL_SIG_CONN_REQ, &ident, 4);

    ble_hs_test_util_hci_rx_disconn_complete_event(2, 0, BLE_ERR_CONN_SPVN_TMO);
    ble_br_test_util_verify_tx_none();
    ble_br_pbap_pce_test_util_verify_connect(BLE_HS_ENOTCONN);
    ble_br_pbap_pce_test_util_verify_no_event();

    /*** The application gives up as the channel is opened. */
    ble_br_pbap_pce_test_util_init(1);
    rc = ble_br_pbap_pce_connect(2);
    TEST_ASSERT_FATAL(rc == 0);
    ble_br_pbap_pce_test_util_sdp_service(BLE_BR_PBAP_PCE_TEST_CHANNEL,
                                          BLE_BR_PBAP_PCE_TEST_PSM, 1);

    rc = ble_br_pbap_pce_disconnect(2);
    TEST_ASSERT(rc == 0);
    ble_br_pbap_pce_test_util_verify_connect(BLE_HS_EDONE);
    ble_br_pbap_pce_test_util_verify_no_event();

    /* Only the request for the channel went out. */
    ble_br_test_util_verify_tx_sig(2, BLE_BR_TEST_UTIL_SIG_CONN_REQ, &ident, 4);
    ble_br_test_util_verify_tx_none();
    rc = ble_br_pbap_pce_disconnect(2);
    TEST_ASSERT(rc == BLE_HS_ENOTCONN);

    /*** The server refuses the session over L2CAP: it has answered, and is
     *   not asked again.
     */
    ble_br_pbap_pce_test_util_init(1);
    rc = ble_br_pbap_pce_connect(2);
    TEST_ASSERT_FATAL(rc == 0);
    ble_br_pbap_pce_test_util_sdp_service(BLE_BR_PBAP_PCE_TEST_CHANNEL,
                                          BLE_BR_PBAP_PCE_TEST_PSM, 1);
    ble_br_pbap_pce_test_util_l2cap_accept(1, 1);

    ble_br_pbap_pce_test_util_l2cap_rx(forbidden, sizeof forbidden);
    ble_br_test_util_l2cap_verify_tx_disconnect(&ble_br_pbap_pce_test_ertm.chan);
    ble_br_test_util_verify_tx_none();
    ble_br_pbap_pce_test_util_verify_connect(BLE_HS_EAUTHOR);
    ble_br_pbap_pce_test_util_verify_no_event();

    /*** The peer refuses the channel, and the server is not on RFCOMM. */
    rc = ble_br_pbap_pce_connect(2);
    TEST_ASSERT_FATAL(rc == 0);
    ble_br_pbap_pce_test_util_sdp_service(0, BLE_BR_PBAP_PCE_TEST_PSM, 1);

    cmd = ble_br_test_util_verify_tx_sig(2, BLE_BR_TEST_UTIL_SIG_CONN_REQ, &ident, 4);
    put_le16(buf + 0, 0);
    put_le16(buf + 2, get_le16(cmd + 2));
    put_le16(buf + 4, 0x0002);
    put_le16(buf + 6, 0);
    ble_br_test_util_rx_sig(2, BLE_BR_TEST_UTIL_SIG_CONN_RSP, ident, buf, 8);

    ble_br_pbap_pce_test_util_verify_connect(BLE_HS_EREJECT);
    ble_br_pbap_pce_test_util_verify_no_event();
    ble_br_pbap_pce_test_util_verify_no_timer();

    ble_br_test_util_verify_tx_none();
    ble_hs_test_util_assert_mbufs_freed(NULL);
}

TEST_CASE_SELF(ble_br_pbap_pce_test_l2cap_pull)
{
    /* 3 new missed calls, then the last bytes of the object. */
    static const uint8_t rsp_end[] = {
        0xa0, 0x00, 0x0e, 0x4c, 0x00, 0x06, 0x09,
        0x01, 0x03, 0x49, 0x00, 0x05, 'e',  'f',
    };
    int rc;

    ble_br_pbap_pce_test_util_l2cap_init_connected();

    /*** A phone book that comes in three responses to one request. */
    ble_br_pbap_pce_test_util_l2cap_pull_start();

    /* One operation at a time. */
    rc = ble_br_pbap_pce_pull_phonebook(2, "telecom/pb.vcf", NULL);
    TEST_ASSERT(rc == BLE_HS_EBUSY);

    ble_br_pbap_pce_test_util_l2cap_rx_body(BLE_BR_PBAP_PCE_TEST_RSP_CONTINUE, 0, "cd");
    ble_br_pbap_pce_test_util_l2cap_verify_ack();
    ble_br_pbap_pce_test_util_verify_data("cd");
    ble_br_pbap_pce_test_util_verify_no_event();

    ble_br_pbap_pce_test_util_l2cap_rx(rsp_end, sizeof rsp_end);
    ble_br_pbap_pce_test_util_l2cap_verify_ack();
    ble_br_pbap_pce_test_util_verify_data("ef");
    ble_br_pbap_pce_test_util_verify_complete_values(
        0, BLE_BR_PBAP_PCE_COMPLETE_F_NEW_MISSED_CALLS, 0, 3);
    ble_br_pbap_pce_test_util_verify_no_event();

    /*** A listing in a folder: the changes of folder are answered one by
     *   one, and the server does not enable the mode for the listing.
     */
    rc = ble_br_pbap_pce_pull_vcard_listing(2, "telecom", NULL);
    TEST_ASSERT_FATAL(rc == 0);
    ble_br_pbap_pce_test_util_l2cap_verify_tx(
        "\x85\x00\x0d\x02\x00\xcb\x00\x00\x00\x01\x01\x00\x03", 13);

    ble_br_pbap_pce_test_util_l2cap_rx("\xa0\x00\x03", 3);
    ble_br_test_util_tx_queue_clear();
    ble_br_test_util_ertm_rx_sframe(&ble_br_pbap_pce_test_ertm, BLE_BR_TEST_UTIL_ERTM_RR,
                                    ++ble_br_pbap_pce_test_ertm.req_seq, 0, 0);

    ble_br_pbap_pce_test_util_l2cap_rx("\xa0\x00\x03", 3);
    ble_br_pbap_pce_test_util_l2cap_verify_tx_get(
        "", "x-bt/vcard-listing", ble_br_pbap_pce_test_params_all,
        sizeof ble_br_pbap_pce_test_params_all);
    ble_br_pbap_pce_test_util_verify_no_event();

    ble_br_pbap_pce_test_util_l2cap_rx_body(BLE_BR_PBAP_PCE_TEST_RSP_CONTINUE,
                                            0, "<a>");
    ble_br_pbap_pce_test_util_l2cap_verify_tx(
        ble_br_pbap_pce_test_get_next_req, sizeof ble_br_pbap_pce_test_get_next_req);
    ble_br_pbap_pce_test_util_verify_data("<a>");

    ble_br_pbap_pce_test_util_l2cap_rx_body(BLE_BR_PBAP_PCE_TEST_RSP_SUCCESS, 0, "</a>");
    ble_br_pbap_pce_test_util_l2cap_verify_ack();
    ble_br_pbap_pce_test_util_verify_data("</a>");
    ble_br_pbap_pce_test_util_verify_complete(0);
    ble_br_pbap_pce_test_util_verify_no_event();

    /*** A phone book the application stops: the server is told at once,
     *   and what it sends meanwhile is dropped.
     */
    ble_br_pbap_pce_test_util_l2cap_pull_start();

    rc = ble_br_pbap_pce_abort(2);
    TEST_ASSERT(rc == 0);
    ble_br_pbap_pce_test_util_l2cap_verify_tx(
        ble_br_pbap_pce_test_abort_req, sizeof ble_br_pbap_pce_test_abort_req);
    rc = ble_br_pbap_pce_abort(2);
    TEST_ASSERT(rc == BLE_HS_EALREADY);

    ble_br_pbap_pce_test_util_l2cap_rx_body(BLE_BR_PBAP_PCE_TEST_RSP_CONTINUE, 0, "cd");
    ble_br_pbap_pce_test_util_l2cap_verify_ack();
    ble_br_pbap_pce_test_util_verify_no_event();

    /* A response with no end of the object may be its last one, with the
     * one to the request to stop still to come: the operation ends once
     * nothing else came for a second.
     */
    ble_br_pbap_pce_test_util_l2cap_rx("\xa0\x00\x03", 3);
    ble_br_pbap_pce_test_util_l2cap_verify_ack();
    ble_br_pbap_pce_test_util_verify_no_event();
    rc = ble_br_pbap_pce_pull_phonebook(2, "telecom/pb.vcf", NULL);
    TEST_ASSERT(rc == BLE_HS_EBUSY);

    ble_br_test_util_time_advance(ble_npl_time_ms_to_ticks32(1000));
    ble_br_pbap_pce_test_util_verify_complete(BLE_HS_EPREEMPTED);
    ble_br_pbap_pce_test_util_verify_no_event();
    ble_br_test_util_verify_tx_none();

    /* It was the last one of the object: the one to the request to stop
     * ends the operation, and the next one starts with the server in step.
     */
    ble_br_pbap_pce_test_util_l2cap_pull_start();

    rc = ble_br_pbap_pce_abort(2);
    TEST_ASSERT(rc == 0);
    ble_br_pbap_pce_test_util_l2cap_verify_tx(
        ble_br_pbap_pce_test_abort_req, sizeof ble_br_pbap_pce_test_abort_req);

    ble_br_pbap_pce_test_util_l2cap_rx("\xa0\x00\x03", 3);
    ble_br_pbap_pce_test_util_l2cap_verify_ack();
    ble_br_pbap_pce_test_util_verify_no_event();
    rc = ble_br_pbap_pce_pull_phonebook(2, "telecom/pb.vcf", NULL);
    TEST_ASSERT(rc == BLE_HS_EBUSY);

    ble_br_pbap_pce_test_act[BLE_BR_PBAP_PCE_EVENT_COMPLETE] =
        BLE_BR_PBAP_PCE_TEST_ACT_PULL;
    ble_br_pbap_pce_test_util_l2cap_rx("\xa0\x00\x03", 3);
    ble_br_pbap_pce_test_util_verify_complete(BLE_HS_EPREEMPTED);
    ble_br_pbap_pce_test_util_verify_no_event();
    TEST_ASSERT(ble_br_pbap_pce_test_act_rc[BLE_BR_PBAP_PCE_EVENT_COMPLETE] == 0);
    ble_br_pbap_pce_test_util_l2cap_verify_tx(
        "\x85\x00\x0d\x02\x00\xcb\x00\x00\x00\x01\x01\x00\x03", 13);

    ble_br_pbap_pce_test_util_l2cap_rx("\xa0\x00\x03", 3);
    ble_br_pbap_pce_test_util_l2cap_verify_tx_get(
        "", "x-bt/vcard-listing", ble_br_pbap_pce_test_params_all,
        sizeof ble_br_pbap_pce_test_params_all);
    ble_br_pbap_pce_test_util_verify_no_event();

    ble_br_pbap_pce_test_util_l2cap_rx_body(BLE_BR_PBAP_PCE_TEST_RSP_SUCCESS, 0, "<a/>");
    ble_br_pbap_pce_test_util_l2cap_verify_ack();
    ble_br_pbap_pce_test_util_verify_data("<a/>");
    ble_br_pbap_pce_test_util_verify_complete(0);
    ble_br_pbap_pce_test_util_verify_no_event();

    /* The application stops it as it gets a piece. */
    ble_br_pbap_pce_test_util_l2cap_pull_start();
    ble_br_pbap_pce_test_data_abort = 1;
    ble_br_pbap_pce_test_util_l2cap_rx_body(BLE_BR_PBAP_PCE_TEST_RSP_CONTINUE, 0, "cd");
    ble_br_pbap_pce_test_util_l2cap_verify_tx(
        ble_br_pbap_pce_test_abort_req, sizeof ble_br_pbap_pce_test_abort_req);
    ble_br_pbap_pce_test_util_verify_data("cd");
    ble_br_pbap_pce_test_util_verify_no_event();

    ble_br_pbap_pce_test_util_l2cap_rx_body(BLE_BR_PBAP_PCE_TEST_RSP_SUCCESS, 0, "ef");
    ble_br_pbap_pce_test_util_l2cap_verify_ack();
    ble_br_pbap_pce_test_util_verify_no_event();

    ble_br_pbap_pce_test_util_l2cap_rx("\xa0\x00\x03", 3);
    ble_br_pbap_pce_test_util_l2cap_verify_ack();
    ble_br_pbap_pce_test_util_verify_complete(BLE_HS_EPREEMPTED);
    ble_br_pbap_pce_test_util_verify_no_event();

    /* The server is ready for the next operation. */
    ble_br_pbap_pce_test_util_l2cap_pull_start();
    ble_br_pbap_pce_test_util_l2cap_rx(rsp_end, sizeof rsp_end);
    ble_br_pbap_pce_test_util_l2cap_verify_ack();
    ble_br_pbap_pce_test_util_verify_data("ef");
    ble_br_pbap_pce_test_util_verify_complete_values(
        0, BLE_BR_PBAP_PCE_COMPLETE_F_NEW_MISSED_CALLS, 0, 3);
    ble_br_pbap_pce_test_util_verify_no_event();

    ble_hs_test_util_assert_mbufs_freed(NULL);
}

TEST_CASE_SELF(ble_br_pbap_pce_test_l2cap_flow_control)
{
    /* All the attributes of vCard 2.1, and all the entries. */
    static const uint8_t params_all[] = {
        0x06, 0x08, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x07,
        0x01, 0x00, 0x04, 0x02, 0xff, 0xff, 0x05, 0x02, 0x00, 0x00,
    };
    /* GET for the next piece, which the server is to wait after too. */
    static const uint8_t get_next_req[] = {
        0x83, 0x00, 0x0a, 0xcb, 0x00, 0x00, 0x00, 0x01, 0x98, 0x01,
    };
    uint8_t pkt[BLE_BR_PBAP_PCE_TEST_PKT_MAX];
    uint16_t len;
    int rc;

    ble_br_pbap_pce_test_util_l2cap_init_connected();
    rc = ble_br_pbap_pce_set_flow_control(2, true);
    TEST_ASSERT(rc == 0);

    /*** The application asks for each piece of an object: the server is
     *   asked for the single response mode, and to wait for a request
     *   after each response.
     */
    rc = ble_br_pbap_pce_pull_phonebook(2, "telecom/pb.vcf", NULL);
    TEST_ASSERT_FATAL(rc == 0);

    len = ble_br_pbap_pce_test_util_make_get(pkt, 1, "telecom/pb.vcf", "x-bt/phonebook",
                                             params_all, sizeof params_all);
    memmove(pkt + 12, pkt + 10, len - 10);
    pkt[10] = 0x98;
    pkt[11] = 0x01;
    len += 2;
    put_be16(pkt + 1, len);
    ble_br_pbap_pce_test_util_l2cap_verify_tx(pkt, len);

    ble_br_pbap_pce_test_util_l2cap_rx_body(BLE_BR_PBAP_PCE_TEST_RSP_CONTINUE, 1, "ab");
    ble_br_pbap_pce_test_util_l2cap_verify_ack();
    ble_br_pbap_pce_test_util_verify_data("ab");
    ble_br_pbap_pce_test_util_verify_no_event();

    rc = ble_br_pbap_pce_next(2);
    TEST_ASSERT(rc == 0);
    ble_br_pbap_pce_test_util_l2cap_verify_tx(get_next_req, sizeof get_next_req);
    ble_br_pbap_pce_test_util_verify_no_event();

    ble_br_pbap_pce_test_util_l2cap_rx_body(BLE_BR_PBAP_PCE_TEST_RSP_SUCCESS, 0, "cd");
    ble_br_pbap_pce_test_util_l2cap_verify_ack();
    ble_br_pbap_pce_test_util_verify_data("cd");
    ble_br_pbap_pce_test_util_verify_no_event();

    rc = ble_br_pbap_pce_next(2);
    TEST_ASSERT(rc == 0);
    ble_br_pbap_pce_test_util_verify_complete(0);
    ble_br_pbap_pce_test_util_verify_no_event();
    ble_br_test_util_verify_tx_none();

    /*** The application stops the object it holds a piece of: the server
     *   waits, so that the operation ends with its answer.
     */
    rc = ble_br_pbap_pce_pull_phonebook(2, "telecom/pb.vcf", NULL);
    TEST_ASSERT_FATAL(rc == 0);
    ble_br_pbap_pce_test_util_l2cap_verify_tx(pkt, len);
    ble_br_pbap_pce_test_util_l2cap_rx_body(BLE_BR_PBAP_PCE_TEST_RSP_CONTINUE, 1, "ab");
    ble_br_pbap_pce_test_util_l2cap_verify_ack();
    ble_br_pbap_pce_test_util_verify_data("ab");

    rc = ble_br_pbap_pce_abort(2);
    TEST_ASSERT(rc == 0);
    ble_br_pbap_pce_test_util_l2cap_verify_tx(
        ble_br_pbap_pce_test_abort_req, sizeof ble_br_pbap_pce_test_abort_req);

    ble_br_pbap_pce_test_util_l2cap_rx("\xa0\x00\x03", 3);
    ble_br_pbap_pce_test_util_l2cap_verify_ack();
    ble_br_pbap_pce_test_util_verify_complete(BLE_HS_EPREEMPTED);
    ble_br_pbap_pce_test_util_verify_no_event();

    ble_br_pbap_pce_test_util_verify_no_timer();
    ble_br_test_util_verify_tx_none();
    ble_hs_test_util_assert_mbufs_freed(NULL);
}

TEST_CASE_SELF(ble_br_pbap_pce_test_l2cap_teardown)
{
    uint8_t buf[4];
    uint8_t ident;
    int rc;

    /*** The connection is lost in the middle of an object. */
    ble_br_pbap_pce_test_util_l2cap_init_connected();
    ble_br_pbap_pce_test_util_l2cap_pull_start();

    ble_hs_test_util_hci_rx_disconn_complete_event(2, 0, BLE_ERR_CONN_SPVN_TMO);
    ble_br_pbap_pce_test_util_verify_complete(BLE_HS_ENOTCONN);
    ble_br_pbap_pce_test_util_verify_disconnect();
    ble_br_pbap_pce_test_util_verify_no_event();

    rc = ble_br_pbap_pce_pull_phonebook(2, "telecom/pb.vcf", NULL);
    TEST_ASSERT(rc == BLE_HS_ENOTCONN);
    ble_br_pbap_pce_test_util_verify_no_timer();
    ble_br_test_util_verify_tx_none();
    ble_hs_test_util_assert_mbufs_freed(NULL);

    /*** The peer closes the channel in the middle of an object. */
    ble_br_pbap_pce_test_util_l2cap_init_connected();
    ble_br_pbap_pce_test_util_l2cap_pull_start();

    put_le16(buf + 0, ble_br_pbap_pce_test_ertm.chan.our_cid);
    put_le16(buf + 2, ble_br_pbap_pce_test_ertm.chan.peer_cid);
    ble_br_test_util_rx_sig(2, BLE_BR_TEST_UTIL_SIG_DISCONN_REQ,
                            ble_br_test_util_next_ident(), buf, 4);
    ble_br_test_util_verify_tx_sig(2, BLE_BR_TEST_UTIL_SIG_DISCONN_RSP, &ident, 4);

    ble_br_pbap_pce_test_util_verify_complete(BLE_HS_ENOTCONN);
    ble_br_pbap_pce_test_util_verify_disconnect();
    ble_br_pbap_pce_test_util_verify_no_event();

    rc = ble_br_pbap_pce_pull_phonebook(2, "telecom/pb.vcf", NULL);
    TEST_ASSERT(rc == BLE_HS_ENOTCONN);
    ble_br_pbap_pce_test_util_verify_no_timer();
    ble_br_test_util_verify_tx_none();

    /* With no operation in course. */
    ble_br_pbap_pce_test_util_l2cap_connect(0);

    put_le16(buf + 0, ble_br_pbap_pce_test_ertm.chan.our_cid);
    put_le16(buf + 2, ble_br_pbap_pce_test_ertm.chan.peer_cid);
    ble_br_test_util_rx_sig(2, BLE_BR_TEST_UTIL_SIG_DISCONN_REQ,
                            ble_br_test_util_next_ident(), buf, 4);
    ble_br_test_util_verify_tx_sig(2, BLE_BR_TEST_UTIL_SIG_DISCONN_RSP, &ident, 4);

    ble_br_pbap_pce_test_util_verify_disconnect();
    ble_br_pbap_pce_test_util_verify_no_event();

    /*** The server stops sending in the middle of an object. */
    ble_br_pbap_pce_test_util_l2cap_connect(0);
    ble_br_pbap_pce_test_util_l2cap_pull_start();

    ble_br_test_util_time_advance(
        ble_npl_time_ms_to_ticks32(BLE_BR_PBAP_PCE_TEST_RSP_TIMEOUT_MS - 1000));
    ble_br_pbap_pce_test_util_l2cap_rx_body(BLE_BR_PBAP_PCE_TEST_RSP_CONTINUE, 0, "cd");
    ble_br_pbap_pce_test_util_l2cap_verify_ack();
    ble_br_pbap_pce_test_util_verify_data("cd");

    TEST_ASSERT(ble_br_test_util_time_advance(ble_npl_time_ms_to_ticks32(
                    BLE_BR_PBAP_PCE_TEST_RSP_TIMEOUT_MS - 1000)) ==
                (int32_t)ble_npl_time_ms_to_ticks32(1000));
    ble_br_pbap_pce_test_util_verify_no_event();
    ble_br_test_util_verify_tx_none();

    ble_br_test_util_time_advance(ble_npl_time_ms_to_ticks32(1000));
    ble_br_pbap_pce_test_util_verify_complete(BLE_HS_ETIMEOUT);
    ble_br_pbap_pce_test_util_verify_disconnect();
    ble_br_pbap_pce_test_util_verify_no_event();
    ble_br_test_util_l2cap_verify_tx_disconnect(&ble_br_pbap_pce_test_ertm.chan);

    rc = ble_br_pbap_pce_pull_phonebook(2, "telecom/pb.vcf", NULL);
    TEST_ASSERT(rc == BLE_HS_ENOTCONN);
    ble_br_pbap_pce_test_util_verify_no_timer();

    /*** The application ends the connection in the middle of an object. */
    ble_br_pbap_pce_test_util_l2cap_connect(0);
    ble_br_pbap_pce_test_util_l2cap_pull_start();

    rc = ble_br_pbap_pce_disconnect(2);
    TEST_ASSERT(rc == 0);
    ble_br_test_util_l2cap_verify_tx_disconnect(&ble_br_pbap_pce_test_ertm.chan);
    ble_br_pbap_pce_test_util_verify_complete(BLE_HS_EPREEMPTED);
    ble_br_pbap_pce_test_util_verify_disconnect();
    ble_br_pbap_pce_test_util_verify_no_event();

    /* As it gets a piece. */
    ble_br_pbap_pce_test_util_l2cap_connect(0);
    ble_br_pbap_pce_test_data_disconnect = 1;

    rc = ble_br_pbap_pce_pull_phonebook(2, "telecom/pb.vcf", NULL);
    TEST_ASSERT_FATAL(rc == 0);
    ble_br_test_util_tx_queue_clear();
    ble_br_pbap_pce_test_util_l2cap_rx_body(BLE_BR_PBAP_PCE_TEST_RSP_CONTINUE, 1, "ab");
    ble_br_test_util_l2cap_verify_tx_disconnect(&ble_br_pbap_pce_test_ertm.chan);
    ble_br_pbap_pce_test_util_verify_data("ab");
    ble_br_pbap_pce_test_util_verify_complete(BLE_HS_EPREEMPTED);
    ble_br_pbap_pce_test_util_verify_disconnect();
    ble_br_pbap_pce_test_util_verify_no_event();

    /*** The server sends something that is no response. */
    ble_br_pbap_pce_test_util_l2cap_connect(0);
    ble_br_pbap_pce_test_util_l2cap_pull_start();

    ble_br_pbap_pce_test_util_l2cap_rx("\xa0\xff\xff", 3);
    ble_br_pbap_pce_test_util_verify_complete(BLE_HS_EBADDATA);
    ble_br_pbap_pce_test_util_verify_disconnect();
    ble_br_pbap_pce_test_util_verify_no_event();
    ble_br_test_util_l2cap_verify_tx_disconnect(&ble_br_pbap_pce_test_ertm.chan);

    ble_br_pbap_pce_test_util_verify_no_timer();
    ble_br_test_util_verify_tx_none();
    ble_hs_test_util_assert_mbufs_freed(NULL);
}

#if MYNEWT_VAL(BLE_BREDR_HFP_HF)
TEST_CASE_SELF(ble_br_pbap_pce_test_l2cap_hfp_hf)
{
    struct ble_br_test_util_link hfp_link;
    uint16_t len;
    int rc;
    int i;

    ble_br_pbap_pce_test_util_init(1);

    ble_br_pbap_pce_test_hfp_connected = 0;
    ble_br_pbap_pce_test_hfp_ring_cnt = 0;
    ble_br_pbap_pce_test_hfp_disconnected = 0;

    ble_hs_test_util_hci_ack_set(
        ble_hs_hci_util_opcode_join(BLE_HCI_OGF_CTLR_BASEBAND, BLE_HCI_OCF_CB_WR_EIR),
        0);
    rc = ble_br_hfp_hf_init(ble_br_pbap_pce_test_hfp_cb, NULL);
    TEST_ASSERT_FATAL(rc == 0);
    ble_hs_test_util_hci_out_clear();

    /*** The peer opens a link to the Hands-Free service over RFCOMM, which
     *   the service level connection is set up on.
     */
    hfp_link.chan = &ble_br_pbap_pce_test_chan;
    hfp_link.dlci = MYNEWT_VAL(BLE_BREDR_HFP_HF_RFCOMM_CHANNEL) << 1;
    hfp_link.cr = 0;
    hfp_link.rx_cnt = 0;

    ble_br_test_util_rfcomm_rx_session(&ble_br_pbap_pce_test_chan, 2);
    ble_br_test_util_rfcomm_rx_open(&ble_br_pbap_pce_test_chan, hfp_link.dlci, 7);
    ble_br_test_util_rfcomm_link_rx_credits(&hfp_link, 100);

    /* Each command gets accepted; the last one comes once connected. */
    for (i = 0; i < 8 && !ble_br_pbap_pce_test_hfp_connected; i++) {
        ble_br_test_util_rfcomm_verify_tx(
            &ble_br_pbap_pce_test_chan,
            BLE_BR_TEST_UTIL_RFCOMM_ADDR(hfp_link.dlci, 0),
            BLE_BR_TEST_UTIL_RFCOMM_UIH, -1, &len);
        ble_br_test_util_rfcomm_link_rx(&hfp_link, "\r\nOK\r\n", 6);
    }
    TEST_ASSERT_FATAL(ble_br_pbap_pce_test_hfp_connected);
    ble_br_test_util_rfcomm_link_verify_tx(&hfp_link, "AT+CLIP=1\r", 10);
    ble_br_test_util_rfcomm_link_rx(&hfp_link, "\r\nOK\r\n", 6);
    ble_br_test_util_verify_tx_none();

    /*** The session with the phone book server goes over a channel of its
     *   own; a call comes in as it is set up.
     */
    rc = ble_br_pbap_pce_connect(2);
    TEST_ASSERT_FATAL(rc == 0);
    ble_br_pbap_pce_test_util_sdp_service(BLE_BR_PBAP_PCE_TEST_CHANNEL,
                                          BLE_BR_PBAP_PCE_TEST_PSM, 1);
    ble_br_pbap_pce_test_util_l2cap_accept(1, 1);

    ble_br_test_util_rfcomm_link_rx(&hfp_link, "\r\nRING\r\n", 8);
    TEST_ASSERT(ble_br_pbap_pce_test_hfp_ring_cnt == 1);
    ble_br_pbap_pce_test_util_verify_no_event();

    ble_br_pbap_pce_test_util_l2cap_rx(ble_br_pbap_pce_test_connect_rsp,
                                       sizeof ble_br_pbap_pce_test_connect_rsp);
    ble_br_pbap_pce_test_util_l2cap_verify_ack();
    ble_br_pbap_pce_test_util_l2cap_verify_connect();

    /*** A phone book is pulled as the call is answered. */
    ble_br_pbap_pce_test_util_l2cap_pull_start();

    rc = ble_br_hfp_hf_answer(2);
    TEST_ASSERT(rc == 0);
    ble_br_test_util_rfcomm_link_verify_tx(&hfp_link, "ATA\r", 4);

    ble_br_pbap_pce_test_util_l2cap_rx_body(BLE_BR_PBAP_PCE_TEST_RSP_CONTINUE, 0, "cd");
    ble_br_pbap_pce_test_util_l2cap_verify_ack();
    ble_br_pbap_pce_test_util_verify_data("cd");

    ble_br_test_util_rfcomm_link_rx(&hfp_link, "\r\nOK\r\n", 6);
    ble_br_test_util_verify_tx_none();

    ble_br_pbap_pce_test_util_l2cap_rx_body(BLE_BR_PBAP_PCE_TEST_RSP_SUCCESS, 0, "ef");
    ble_br_pbap_pce_test_util_l2cap_verify_ack();
    ble_br_pbap_pce_test_util_verify_data("ef");
    ble_br_pbap_pce_test_util_verify_complete(0);
    ble_br_pbap_pce_test_util_verify_no_event();

    /*** The channel of the phone book server is closed; the Hands-Free
     *   link stays.
     */
    rc = ble_br_pbap_pce_disconnect(2);
    TEST_ASSERT(rc == 0);
    ble_br_pbap_pce_test_util_l2cap_verify_tx(ble_br_pbap_pce_test_disconnect_req,
                                              sizeof ble_br_pbap_pce_test_disconnect_req);
    ble_br_pbap_pce_test_util_l2cap_rx("\xa0\x00\x03", 3);
    ble_br_pbap_pce_test_util_verify_disconnect();
    ble_br_test_util_l2cap_verify_tx_disconnect(&ble_br_pbap_pce_test_ertm.chan);
    ble_br_test_util_verify_tx_none();
    TEST_ASSERT(!ble_br_pbap_pce_test_hfp_disconnected);

    rc = ble_br_hfp_hf_hangup(2);
    TEST_ASSERT(rc == 0);
    ble_br_test_util_rfcomm_link_verify_tx(&hfp_link, "AT+CHUP\r", 8);
    ble_br_test_util_rfcomm_link_rx(&hfp_link, "\r\nOK\r\n", 6);

    /*** Both go with the connection. */
    ble_br_pbap_pce_test_util_l2cap_connect(0);
    ble_br_pbap_pce_test_util_l2cap_pull_start();

    ble_hs_test_util_hci_rx_disconn_complete_event(2, 0, BLE_ERR_CONN_SPVN_TMO);
    ble_br_pbap_pce_test_util_verify_complete(BLE_HS_ENOTCONN);
    ble_br_pbap_pce_test_util_verify_disconnect();
    ble_br_pbap_pce_test_util_verify_no_event();
    TEST_ASSERT(ble_br_pbap_pce_test_hfp_disconnected);

    ble_br_test_util_verify_tx_none();
    ble_hs_test_util_assert_mbufs_freed(NULL);
}
#endif

#else

TEST_CASE_SELF(ble_br_pbap_pce_test_rfcomm_only)
{
    int rc;

    /*** A server on L2CAP too: the host has no enhanced retransmission
     *   mode, so the session goes over RFCOMM.
     */
    ble_br_pbap_pce_test_util_init(1);

    ble_br_pbap_pce_test_link.chan = &ble_br_pbap_pce_test_chan;
    ble_br_pbap_pce_test_link.dlci = BLE_BR_PBAP_PCE_TEST_DLCI;
    ble_br_pbap_pce_test_link.cr = 1;
    ble_br_pbap_pce_test_link.rx_cnt = 0;

    rc = ble_br_pbap_pce_connect(2);
    TEST_ASSERT_FATAL(rc == 0);
    ble_br_pbap_pce_test_util_sdp_service(BLE_BR_PBAP_PCE_TEST_CHANNEL, 0x1005, 1);

    ble_br_test_util_rfcomm_rx_accept(&ble_br_pbap_pce_test_chan, 2,
                                      BLE_BR_PBAP_PCE_TEST_DLCI, 7);
    ble_br_test_util_rfcomm_link_rx_credits(&ble_br_pbap_pce_test_link, 100);
    ble_br_pbap_pce_test_util_verify_tx(ble_br_pbap_pce_test_connect_req_features,
                                        sizeof ble_br_pbap_pce_test_connect_req_features);
    ble_br_test_util_verify_tx_none();

    ble_br_pbap_pce_test_util_rx(ble_br_pbap_pce_test_connect_rsp,
                                 sizeof ble_br_pbap_pce_test_connect_rsp);
    ble_br_pbap_pce_test_util_verify_connect(0);
    ble_br_pbap_pce_test_util_verify_no_event();

    ble_br_pbap_pce_test_util_pull_listing("");

    /*** One on L2CAP only cannot be reached. */
    ble_br_pbap_pce_test_util_init(1);
    rc = ble_br_pbap_pce_connect(2);
    TEST_ASSERT_FATAL(rc == 0);
    ble_br_pbap_pce_test_util_sdp_service(0, 0x1005, 1);
    ble_br_pbap_pce_test_util_verify_connect(BLE_HS_ENOENT);
    ble_br_pbap_pce_test_util_verify_no_event();

    ble_br_test_util_verify_tx_none();
    ble_hs_test_util_assert_mbufs_freed(NULL);
}

#endif

#endif

TEST_SUITE(ble_br_pbap_pce_test_suite)
{
#if MYNEWT_VAL(BLE_BREDR_PBAP_PCE)
    ble_br_pbap_pce_test_sdp_record();
    ble_br_pbap_pce_test_connect();
    ble_br_pbap_pce_test_two_servers();
    ble_br_pbap_pce_test_connect_fail();
    ble_br_pbap_pce_test_pull_phonebook();
    ble_br_pbap_pce_test_pull_size();
    ble_br_pbap_pce_test_pull_listing();
    ble_br_pbap_pce_test_pull_entry();
    ble_br_pbap_pce_test_errors();
    ble_br_pbap_pce_test_invalid();
    ble_br_pbap_pce_test_abort();
    ble_br_pbap_pce_test_timeout();
    ble_br_pbap_pce_test_link_closed();
    ble_br_pbap_pce_test_conn_lost();
    ble_br_pbap_pce_test_disconnect();
    ble_br_pbap_pce_test_callbacks();
    ble_br_pbap_pce_test_close_order();
    ble_br_pbap_pce_test_sdp_stale();
    ble_br_pbap_pce_test_flow_control();
#if MYNEWT_VAL(BLE_BREDR_HFP_HF)
    ble_br_pbap_pce_test_hfp_hf();
#endif
    ble_br_pbap_pce_test_connect_features();
#if MYNEWT_VAL(BLE_BREDR_L2CAP_ERTM)
    ble_br_pbap_pce_test_l2cap_connect();
    ble_br_pbap_pce_test_l2cap_fallback();
    ble_br_pbap_pce_test_l2cap_pull();
    ble_br_pbap_pce_test_l2cap_flow_control();
    ble_br_pbap_pce_test_l2cap_teardown();
#if MYNEWT_VAL(BLE_BREDR_HFP_HF)
    ble_br_pbap_pce_test_l2cap_hfp_hf();
#endif
#else
    ble_br_pbap_pce_test_rfcomm_only();
#endif
#endif
}
