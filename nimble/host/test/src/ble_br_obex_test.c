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

#if MYNEWT_VAL(BLE_BREDR_PBAP_PCE)

/* Where the service of the peer is, and the link to it. */
#define BLE_BR_OBEX_TEST_CHANNEL 4
#define BLE_BR_OBEX_TEST_DLCI    (BLE_BR_OBEX_TEST_CHANNEL << 1)

/* How long the server takes to answer at most. */
#define BLE_BR_OBEX_TEST_CONNECT_TIMEOUT_MS 30000
#define BLE_BR_OBEX_TEST_RSP_TIMEOUT_MS     20000

/* How long the response to an ABORT may come after the end of an object. */
#define BLE_BR_OBEX_TEST_SETTLE_TIMEOUT_MS 1000

#define BLE_BR_OBEX_TEST_HDRS_MAX 512

static const uint8_t ble_br_obex_test_addr[BLE_DEV_ADDR_LEN] = {
    0x01, 0x02, 0x03, 0x04, 0x05, 0x06,
};

static const uint8_t ble_br_obex_test_target[] = {
    0x79, 0x61, 0x35, 0xf0, 0xf0, 0xc5, 0x11, 0xd8,
    0x09, 0x66, 0x08, 0x00, 0x20, 0x0c, 0x9a, 0x66,
};

/* CONNECT: version 1.0, packets of up to 512 bytes, and the target. */
static const uint8_t ble_br_obex_test_connect_req[] = {
    0x80, 0x00, 0x1a, 0x10, 0x00, 0x02, 0x00, 0x46, 0x00,
    0x13, 0x79, 0x61, 0x35, 0xf0, 0xf0, 0xc5, 0x11, 0xd8,
    0x09, 0x66, 0x08, 0x00, 0x20, 0x0c, 0x9a, 0x66,
};

/* Success: packets of up to 1024 bytes, connection 1, and who answers. */
static const uint8_t ble_br_obex_test_connect_rsp[] = {
    0xa0, 0x00, 0x1f, 0x10, 0x00, 0x04, 0x00, 0xcb, 0x00, 0x00, 0x00,
    0x01, 0x4a, 0x00, 0x13, 0x79, 0x61, 0x35, 0xf0, 0xf0, 0xc5, 0x11,
    0xd8, 0x09, 0x66, 0x08, 0x00, 0x20, 0x0c, 0x9a, 0x66,
};

/* GET for the next part of an object, ABORT and DISCONNECT, on connection 1. */
static const uint8_t ble_br_obex_test_get_next_req[] = {
    0x83, 0x00, 0x08, 0xcb, 0x00, 0x00, 0x00, 0x01,
};
static const uint8_t ble_br_obex_test_abort_req[] = {
    0xff, 0x00, 0x08, 0xcb, 0x00, 0x00, 0x00, 0x01,
};
static const uint8_t ble_br_obex_test_disconnect_req[] = {
    0x81, 0x00, 0x08, 0xcb, 0x00, 0x00, 0x00, 0x01,
};

static const uint8_t ble_br_obex_test_rsp_success[] = { 0xa0, 0x00, 0x03 };

static struct ble_br_obex ble_br_obex_test_obex;
static struct ble_br_test_util_chan ble_br_obex_test_chan;
static struct ble_br_test_util_link ble_br_obex_test_link;
static int ble_br_obex_test_connected_cnt;
static int ble_br_obex_test_connected_status;
static int ble_br_obex_test_disconnected_cnt;
static int ble_br_obex_test_disconnected_status;
static int ble_br_obex_test_rsp_cnt;
static uint8_t ble_br_obex_test_rsp_code;
static uint8_t ble_br_obex_test_rsp_hdrs[BLE_BR_OBEX_TEST_HDRS_MAX];
static uint16_t ble_br_obex_test_rsp_hdrs_len;
static int ble_br_obex_test_cb_arg;

static void
ble_br_obex_test_connected(struct ble_br_obex *obex, int status, void *arg)
{
    TEST_ASSERT(obex == &ble_br_obex_test_obex);
    TEST_ASSERT(arg == &ble_br_obex_test_cb_arg);

    ble_br_obex_test_connected_cnt++;
    ble_br_obex_test_connected_status = status;
}

static void
ble_br_obex_test_disconnected(struct ble_br_obex *obex, int status, void *arg)
{
    TEST_ASSERT(obex == &ble_br_obex_test_obex);
    TEST_ASSERT(arg == &ble_br_obex_test_cb_arg);

    ble_br_obex_test_disconnected_cnt++;
    ble_br_obex_test_disconnected_status = status;
}

static void
ble_br_obex_test_response(struct ble_br_obex *obex, uint8_t code,
                          const uint8_t *hdrs, uint16_t hdrs_len, void *arg)
{
    TEST_ASSERT(obex == &ble_br_obex_test_obex);
    TEST_ASSERT(arg == &ble_br_obex_test_cb_arg);
    TEST_ASSERT_FATAL(hdrs_len <= sizeof ble_br_obex_test_rsp_hdrs);

    ble_br_obex_test_rsp_cnt++;
    ble_br_obex_test_rsp_code = code;
    memcpy(ble_br_obex_test_rsp_hdrs, hdrs, hdrs_len);
    ble_br_obex_test_rsp_hdrs_len = hdrs_len;
}

static const struct ble_br_obex_ops ble_br_obex_test_ops = {
    .connected = ble_br_obex_test_connected,
    .disconnected = ble_br_obex_test_disconnected,
    .response = ble_br_obex_test_response,
};

/**
 * Starts the host with an encrypted connection and a session that is not
 * open yet.
 */
static void
ble_br_obex_test_util_init(void)
{
    /* The packets below are made for these sizes. */
    TEST_ASSERT_FATAL(MYNEWT_VAL(BLE_BREDR_OBEX_MAX_PKT_LEN) == 512);
    TEST_ASSERT_FATAL(MYNEWT_VAL(BLE_BREDR_RFCOMM_MTU) == 127);

    ble_br_test_util_init();

    ble_br_obex_test_connected_cnt = 0;
    ble_br_obex_test_connected_status = -1;
    ble_br_obex_test_disconnected_cnt = 0;
    ble_br_obex_test_disconnected_status = -1;
    ble_br_obex_test_rsp_cnt = 0;
    ble_br_obex_test_rsp_code = 0;
    ble_br_obex_test_rsp_hdrs_len = 0;

    ble_br_obex_init(&ble_br_obex_test_obex, &ble_br_obex_test_ops,
                     &ble_br_obex_test_cb_arg);

    ble_br_test_util_create_conn(2, ble_br_obex_test_addr, 1);
}

static void
ble_br_obex_test_util_rx(const void *data, uint16_t len)
{
    ble_br_test_util_rfcomm_link_rx(&ble_br_obex_test_link, data, len);
}

static void
ble_br_obex_test_util_verify_tx(const void *data, uint16_t len)
{
    ble_br_test_util_rfcomm_link_verify_tx(&ble_br_obex_test_link, data, len);
}

/**
 * Has the host open the link to the service of the peer, on which it asks
 * for a session.
 *
 * @param credits               The credits the peer gives the host.
 */
static void
ble_br_obex_test_util_open(uint8_t credits)
{
    int rc;

    ble_br_obex_test_link.chan = &ble_br_obex_test_chan;
    ble_br_obex_test_link.dlci = BLE_BR_OBEX_TEST_DLCI;
    ble_br_obex_test_link.cr = 1;
    ble_br_obex_test_link.rx_cnt = 0;

    rc = ble_br_obex_connect(&ble_br_obex_test_obex, 2,
                             BLE_BR_OBEX_TEST_CHANNEL, ble_br_obex_test_target,
                             sizeof ble_br_obex_test_target);
    TEST_ASSERT_FATAL(rc == 0);

    ble_br_test_util_rfcomm_rx_accept(&ble_br_obex_test_chan, 2,
                                      BLE_BR_OBEX_TEST_DLCI, credits);

    ble_br_obex_test_util_verify_tx(ble_br_obex_test_connect_req,
                                    sizeof ble_br_obex_test_connect_req);
    ble_br_test_util_verify_tx_none();
    TEST_ASSERT(ble_br_obex_test_connected_cnt == 0);
}

/**
 * Starts the host and opens a session, connection 1 of the server.
 *
 * @param credits               The credits the peer gives the host; one
 *                                  goes in the request for the session.
 */
static void
ble_br_obex_test_util_init_connected(uint8_t credits)
{
    ble_br_obex_test_util_init();
    ble_br_obex_test_util_open(credits);

    ble_br_obex_test_util_rx(ble_br_obex_test_connect_rsp,
                             sizeof ble_br_obex_test_connect_rsp);
    TEST_ASSERT_FATAL(ble_br_obex_test_connected_cnt == 1);
    TEST_ASSERT(ble_br_obex_test_connected_status == 0);
    ble_br_test_util_verify_tx_none();
}

/**
 * Sends a GET for an object of the specified type.
 */
static void
ble_br_obex_test_util_get(const void *type, uint16_t type_len)
{
    struct ble_br_obex_buf buf;
    int rc;

    rc = ble_br_obex_req_begin(&ble_br_obex_test_obex, BLE_BR_OBEX_OP_GET, 0, &buf);
    TEST_ASSERT_FATAL(rc == 0);
    rc = ble_br_obex_put_bytes(&buf, BLE_BR_OBEX_HDR_TYPE, type, type_len);
    TEST_ASSERT_FATAL(rc == 0);
    rc = ble_br_obex_req_send(&ble_br_obex_test_obex, &buf);
    TEST_ASSERT_FATAL(rc == 0);
}

/**
 * Sends a GET for an object of type "a", and verifies it.
 */
static void
ble_br_obex_test_util_get_a(void)
{
    static const uint8_t req[] = {
        0x83, 0x00, 0x0d, 0xcb, 0x00, 0x00, 0x00,
        0x01, 0x42, 0x00, 0x05, 'a',  0x00,
    };

    ble_br_obex_test_util_get("a", 2);
    ble_br_obex_test_util_verify_tx(req, sizeof req);
    ble_br_test_util_verify_tx_none();
}

/**
 * Lets time pass and runs the timer of the session.
 *
 * @return                      The ticks until the timer expires.
 */
static int32_t
ble_br_obex_test_util_time_advance(int32_t ms)
{
    int32_t ticks;

    os_time_advance(ble_npl_time_ms_to_ticks32(ms));

    ticks = BLE_HS_FOREVER;
    ble_br_obex_timer(&ble_br_obex_test_obex, ble_npl_time_get(), &ticks);

    return ticks;
}

static void
ble_br_obex_test_util_verify_rsp(int cnt, uint8_t code, const void *hdrs, uint16_t hdrs_len)
{
    TEST_ASSERT(ble_br_obex_test_rsp_cnt == cnt);
    TEST_ASSERT(ble_br_obex_test_rsp_code == code);
    TEST_ASSERT_FATAL(ble_br_obex_test_rsp_hdrs_len == hdrs_len);
    TEST_ASSERT(memcmp(ble_br_obex_test_rsp_hdrs, hdrs, hdrs_len) == 0);
}

/**
 * Verifies the session ended with the specified status, and that the host
 * closed the link.
 */
static void
ble_br_obex_test_util_verify_failed(int status)
{
    TEST_ASSERT(ble_br_obex_test_disconnected_cnt == 1);
    TEST_ASSERT(ble_br_obex_test_disconnected_status == status);
    ble_br_test_util_rfcomm_link_verify_tx_close(&ble_br_obex_test_link);
}

TEST_CASE_SELF(ble_br_obex_test_hdr_encode)
{
    /* Name "pb", an empty name, type "a", connection 0x01020304. */
    static const uint8_t exp[] = {
        0x01, 0x00, 0x09, 0x00, 'p', 0x00, 'b',  0x00, 0x00, 0x01, 0x00,
        0x03, 0x42, 0x00, 0x05, 'a', 0x00, 0xcb, 0x01, 0x02, 0x03, 0x04,
    };
    /* U+00E9, U+20AC and U+1F600, the last one as a surrogate pair. */
    static const char text[] = "\xc3\xa9\xe2\x82\xac\xf0\x9f\x98\x80";
    static const uint8_t exp_text[] = {
        0x01, 0x00, 0x0d, 0x00, 0xe9, 0x20, 0xac,
        0xd8, 0x3d, 0xde, 0x00, 0x00, 0x00,
    };
    struct ble_br_obex_buf buf;
    uint8_t data[32];
    int rc;

    memset(data, 0xff, sizeof data);
    buf.data = data;
    buf.size = sizeof exp;
    buf.len = 0;

    rc = ble_br_obex_put_unicode(&buf, BLE_BR_OBEX_HDR_NAME, "pb", 2);
    TEST_ASSERT(rc == 0);
    rc = ble_br_obex_put_unicode(&buf, BLE_BR_OBEX_HDR_NAME, NULL, 0);
    TEST_ASSERT(rc == 0);
    rc = ble_br_obex_put_bytes(&buf, BLE_BR_OBEX_HDR_TYPE, "a", 2);
    TEST_ASSERT(rc == 0);
    rc = ble_br_obex_put_u32(&buf, BLE_BR_OBEX_HDR_CONN_ID, 0x01020304);
    TEST_ASSERT(rc == 0);

    TEST_ASSERT_FATAL(buf.len == sizeof exp);
    TEST_ASSERT(memcmp(data, exp, sizeof exp) == 0);

    /*** Nothing goes past the end of the buffer. */
    rc = ble_br_obex_put_bytes(&buf, BLE_BR_OBEX_HDR_BODY, NULL, 0);
    TEST_ASSERT(rc == BLE_HS_EMSGSIZE);
    rc = ble_br_obex_put_u32(&buf, BLE_BR_OBEX_HDR_LENGTH, 1);
    TEST_ASSERT(rc == BLE_HS_EMSGSIZE);
    rc = ble_br_obex_put_unicode(&buf, BLE_BR_OBEX_HDR_NAME, NULL, 0);
    TEST_ASSERT(rc == BLE_HS_EMSGSIZE);

    buf.len = 0;
    buf.size = 8;
    rc = ble_br_obex_put_unicode(&buf, BLE_BR_OBEX_HDR_NAME, "pb", 2);
    TEST_ASSERT(rc == BLE_HS_EMSGSIZE);
    rc = ble_br_obex_put_bytes(&buf, BLE_BR_OBEX_HDR_BODY, exp, 6);
    TEST_ASSERT(rc == BLE_HS_EMSGSIZE);
    rc = ble_br_obex_put_u32(&buf, BLE_BR_OBEX_HDR_LENGTH, 1);
    TEST_ASSERT(rc == 0);
    rc = ble_br_obex_put_u32(&buf, BLE_BR_OBEX_HDR_LENGTH, 1);
    TEST_ASSERT(rc == BLE_HS_EMSGSIZE);

    TEST_ASSERT(buf.len == 5);
    TEST_ASSERT(data[sizeof exp] == 0xff);

    /*** Text outside ASCII. */
    buf.len = 0;
    buf.size = sizeof data;
    rc = ble_br_obex_put_unicode(&buf, BLE_BR_OBEX_HDR_NAME, text, strlen(text));
    TEST_ASSERT(rc == 0);
    TEST_ASSERT_FATAL(buf.len == sizeof exp_text);
    TEST_ASSERT(memcmp(data, exp_text, sizeof exp_text) == 0);

    /*** Text that is not UTF-8: a lone continuation byte, a sequence cut
     * short, a surrogate.
     */
    buf.len = 0;
    rc = ble_br_obex_put_unicode(&buf, BLE_BR_OBEX_HDR_NAME, "a\x80", 2);
    TEST_ASSERT(rc == BLE_HS_EINVAL);
    rc = ble_br_obex_put_unicode(&buf, BLE_BR_OBEX_HDR_NAME, "\xe2\x82", 2);
    TEST_ASSERT(rc == BLE_HS_EINVAL);
    rc = ble_br_obex_put_unicode(&buf, BLE_BR_OBEX_HDR_NAME,
                                 "\xc3"
                                 "a",
                                 2);
    TEST_ASSERT(rc == BLE_HS_EINVAL);
    rc = ble_br_obex_put_unicode(&buf, BLE_BR_OBEX_HDR_NAME, "\xed\xa0\x80", 3);
    TEST_ASSERT(rc == BLE_HS_EINVAL);
    rc = ble_br_obex_put_unicode(&buf, BLE_BR_OBEX_HDR_NAME, "\xff", 1);
    TEST_ASSERT(rc == BLE_HS_EINVAL);
    TEST_ASSERT(buf.len == 0);

    /*** Code points in more bytes than they take: "/" in two, three and
     * four, and U+07FF in three.
     */
    rc = ble_br_obex_put_unicode(&buf, BLE_BR_OBEX_HDR_NAME, "\xc0\xaf", 2);
    TEST_ASSERT(rc == BLE_HS_EINVAL);
    rc = ble_br_obex_put_unicode(&buf, BLE_BR_OBEX_HDR_NAME, "\xc1\xbf", 2);
    TEST_ASSERT(rc == BLE_HS_EINVAL);
    rc = ble_br_obex_put_unicode(&buf, BLE_BR_OBEX_HDR_NAME, "\xe0\x80\xaf", 3);
    TEST_ASSERT(rc == BLE_HS_EINVAL);
    rc = ble_br_obex_put_unicode(&buf, BLE_BR_OBEX_HDR_NAME, "\xe0\x9f\xbf", 3);
    TEST_ASSERT(rc == BLE_HS_EINVAL);
    rc = ble_br_obex_put_unicode(&buf, BLE_BR_OBEX_HDR_NAME, "\xf0\x80\x80\xaf", 4);
    TEST_ASSERT(rc == BLE_HS_EINVAL);
    rc = ble_br_obex_put_unicode(&buf, BLE_BR_OBEX_HDR_NAME, "\xf0\x8f\xbf\xbf", 4);
    TEST_ASSERT(rc == BLE_HS_EINVAL);
    TEST_ASSERT(buf.len == 0);

    /* The first ones that take two, three and four bytes. */
    rc = ble_br_obex_put_unicode(&buf, BLE_BR_OBEX_HDR_NAME,
                                 "\xc2\x80\xe0\xa0\x80\xf0\x90\x80\x80", 9);
    TEST_ASSERT(rc == 0);
    TEST_ASSERT(buf.len == 3 + 2 * 5);
}

/**
 * Verifies a header of a list is malformed: it is cut after each of its
 * bytes but the last one too.
 */
static void
ble_br_obex_test_util_verify_bad_hdr(const uint8_t *data, uint16_t len)
{
    struct ble_br_obex_hdr hdr;
    const uint8_t *p;
    uint16_t left;
    int rc;

    p = data;
    left = len;
    rc = ble_br_obex_hdr_next(&p, &left, &hdr);
    TEST_ASSERT(rc == BLE_HS_EBADDATA);
    TEST_ASSERT(p == data);
    TEST_ASSERT(left == len);
}

TEST_CASE_SELF(ble_br_obex_test_hdr_decode)
{
    /* Name "pb", an empty body, who "ab", a single byte, a length. */
    static const uint8_t hdrs[] = {
        0x01, 0x00, 0x09, 0x00, 'p', 0x00, 'b',  0x00, 0x00, 0x48, 0x00, 0x03,
        0x4a, 0x00, 0x05, 'a',  'b', 0x97, 0x05, 0xc3, 0x00, 0x01, 0x02, 0x03,
    };
    static const uint8_t short_len[] = { 0x48, 0x00, 0x02, 0x00 };
    static const uint8_t long_len[] = { 0x48, 0x00, 0x05, 0x00 };
    static const uint8_t huge_len[] = { 0x48, 0xff, 0xff, 0x00 };
    static const uint8_t odd_text[] = { 0x01, 0x00, 0x06, 0x00, 'p', 0x00 };
    struct ble_br_obex_hdr hdr;
    const uint8_t *p;
    uint16_t len;
    uint16_t i;
    int rc;

    p = hdrs;
    len = sizeof hdrs;

    rc = ble_br_obex_hdr_next(&p, &len, &hdr);
    TEST_ASSERT_FATAL(rc == 0);
    TEST_ASSERT(hdr.id == BLE_BR_OBEX_HDR_NAME);
    TEST_ASSERT(hdr.data == hdrs + 3);
    TEST_ASSERT(hdr.len == 6);

    rc = ble_br_obex_hdr_next(&p, &len, &hdr);
    TEST_ASSERT_FATAL(rc == 0);
    TEST_ASSERT(hdr.id == BLE_BR_OBEX_HDR_BODY);
    TEST_ASSERT(hdr.len == 0);

    rc = ble_br_obex_hdr_next(&p, &len, &hdr);
    TEST_ASSERT_FATAL(rc == 0);
    TEST_ASSERT(hdr.id == BLE_BR_OBEX_HDR_WHO);
    TEST_ASSERT(hdr.data == hdrs + 15);
    TEST_ASSERT(hdr.len == 2);

    rc = ble_br_obex_hdr_next(&p, &len, &hdr);
    TEST_ASSERT_FATAL(rc == 0);
    TEST_ASSERT(hdr.id == 0x97);
    TEST_ASSERT(hdr.val == 5);

    rc = ble_br_obex_hdr_next(&p, &len, &hdr);
    TEST_ASSERT_FATAL(rc == 0);
    TEST_ASSERT(hdr.id == BLE_BR_OBEX_HDR_LENGTH);
    TEST_ASSERT(hdr.val == 0x00010203);

    TEST_ASSERT(p == hdrs + sizeof hdrs);
    TEST_ASSERT(len == 0);
    rc = ble_br_obex_hdr_next(&p, &len, &hdr);
    TEST_ASSERT(rc == BLE_HS_EDONE);

    /*** Lengths that do not fit. */
    ble_br_obex_test_util_verify_bad_hdr(short_len, sizeof short_len);
    ble_br_obex_test_util_verify_bad_hdr(long_len, sizeof long_len);
    ble_br_obex_test_util_verify_bad_hdr(huge_len, sizeof huge_len);
    ble_br_obex_test_util_verify_bad_hdr(odd_text, sizeof odd_text);

    /*** Headers cut short: the name, who, the single byte, the length. */
    for (i = 1; i < 9; i++) {
        ble_br_obex_test_util_verify_bad_hdr(hdrs, i);
    }
    for (i = 1; i < 5; i++) {
        ble_br_obex_test_util_verify_bad_hdr(hdrs + 12, i);
    }
    ble_br_obex_test_util_verify_bad_hdr(hdrs + 17, 1);
    for (i = 1; i < 5; i++) {
        ble_br_obex_test_util_verify_bad_hdr(hdrs + 19, i);
    }
}

TEST_CASE_SELF(ble_br_obex_test_connect)
{
    /* SETPATH to folder "pb", which is not to be created, on connection 1. */
    static const uint8_t setpath[] = {
        0x85, 0x00, 0x13, 0x02, 0x00, 0xcb, 0x00, 0x00, 0x00, 0x01,
        0x01, 0x00, 0x09, 0x00, 'p',  0x00, 'b',  0x00, 0x00,
    };
    struct ble_br_obex_buf buf;
    int rc;

    ble_br_obex_test_util_init();

    /* No session yet. */
    rc = ble_br_obex_req_begin(&ble_br_obex_test_obex, BLE_BR_OBEX_OP_GET, 0, &buf);
    TEST_ASSERT(rc == BLE_HS_ENOTCONN);
    rc = ble_br_obex_disconnect(&ble_br_obex_test_obex);
    TEST_ASSERT(rc == BLE_HS_ENOTCONN);
    rc = ble_br_obex_abort(&ble_br_obex_test_obex);
    TEST_ASSERT(rc == BLE_HS_EINVAL);

    ble_br_obex_test_util_open(7);

    rc = ble_br_obex_connect(&ble_br_obex_test_obex, 2,
                             BLE_BR_OBEX_TEST_CHANNEL, ble_br_obex_test_target,
                             sizeof ble_br_obex_test_target);
    TEST_ASSERT(rc == BLE_HS_EALREADY);
    rc = ble_br_obex_req_begin(&ble_br_obex_test_obex, BLE_BR_OBEX_OP_GET, 0, &buf);
    TEST_ASSERT(rc == BLE_HS_ENOTCONN);

    ble_br_obex_test_util_rx(ble_br_obex_test_connect_rsp,
                             sizeof ble_br_obex_test_connect_rsp);
    TEST_ASSERT(ble_br_obex_test_connected_cnt == 1);
    TEST_ASSERT(ble_br_obex_test_connected_status == 0);

    /*** The connection the server gave goes first in each request. */
    ble_br_obex_test_util_get_a();
    ble_br_obex_test_util_rx(ble_br_obex_test_rsp_success,
                             sizeof ble_br_obex_test_rsp_success);
    ble_br_obex_test_util_verify_rsp(1, BLE_BR_OBEX_RSP_SUCCESS, NULL, 0);

    rc = ble_br_obex_req_begin(&ble_br_obex_test_obex, BLE_BR_OBEX_OP_SETPATH,
                               BLE_BR_OBEX_SETPATH_F_NO_CREATE, &buf);
    TEST_ASSERT_FATAL(rc == 0);
    rc = ble_br_obex_put_unicode(&buf, BLE_BR_OBEX_HDR_NAME, "pb", 2);
    TEST_ASSERT_FATAL(rc == 0);
    rc = ble_br_obex_req_send(&ble_br_obex_test_obex, &buf);
    TEST_ASSERT_FATAL(rc == 0);
    ble_br_obex_test_util_verify_tx(setpath, sizeof setpath);

    /* One request at a time. */
    rc = ble_br_obex_req_begin(&ble_br_obex_test_obex, BLE_BR_OBEX_OP_GET, 0, &buf);
    TEST_ASSERT(rc == BLE_HS_EBUSY);
    rc = ble_br_obex_disconnect(&ble_br_obex_test_obex);
    TEST_ASSERT(rc == BLE_HS_EBUSY);

    ble_br_obex_test_util_rx(ble_br_obex_test_rsp_success,
                             sizeof ble_br_obex_test_rsp_success);
    ble_br_obex_test_util_verify_rsp(2, BLE_BR_OBEX_RSP_SUCCESS, NULL, 0);

    /* Requests the client does not make. */
    rc = ble_br_obex_req_begin(&ble_br_obex_test_obex, BLE_BR_OBEX_OP_CONNECT,
                               0, &buf);
    TEST_ASSERT(rc == BLE_HS_EINVAL);

    TEST_ASSERT(ble_br_obex_test_connected_cnt == 1);
    TEST_ASSERT(ble_br_obex_test_disconnected_cnt == 0);
    ble_br_test_util_verify_tx_none();
    ble_hs_test_util_assert_mbufs_freed(NULL);
}

TEST_CASE_SELF(ble_br_obex_test_connect_no_conn_id)
{
    /* Success, with packets of up to 255 bytes and nothing else. */
    static const uint8_t rsp[] = { 0xa0, 0x00, 0x07, 0x10, 0x00, 0x00, 0xff };
    static const uint8_t req[] = { 0x83, 0x00, 0x08, 0x42,
                                   0x00, 0x05, 'a',  0x00 };
    struct ble_br_obex_buf buf;
    uint8_t body[255];
    int rc;

    ble_br_obex_test_util_init();
    ble_br_obex_test_util_open(7);

    ble_br_obex_test_util_rx(rsp, sizeof rsp);
    TEST_ASSERT(ble_br_obex_test_connected_cnt == 1);
    TEST_ASSERT(ble_br_obex_test_connected_status == 0);

    ble_br_obex_test_util_get("a", 2);
    ble_br_obex_test_util_verify_tx(req, sizeof req);
    ble_br_obex_test_util_rx(ble_br_obex_test_rsp_success,
                             sizeof ble_br_obex_test_rsp_success);

    /*** A request is as long as the server takes at most. */
    memset(body, 0, sizeof body);
    rc = ble_br_obex_req_begin(&ble_br_obex_test_obex, BLE_BR_OBEX_OP_GET, 0, &buf);
    TEST_ASSERT_FATAL(rc == 0);
    TEST_ASSERT(buf.size == 255 - 3);
    rc = ble_br_obex_put_bytes(&buf, BLE_BR_OBEX_HDR_TYPE, body, 255 - 3 - 2);
    TEST_ASSERT(rc == BLE_HS_EMSGSIZE);
    rc = ble_br_obex_put_bytes(&buf, BLE_BR_OBEX_HDR_TYPE, body, 255 - 3 - 3);
    TEST_ASSERT(rc == 0);
    TEST_ASSERT(buf.len == buf.size);

    ble_br_test_util_verify_tx_none();
    ble_hs_test_util_assert_mbufs_freed(NULL);
}

TEST_CASE_SELF(ble_br_obex_test_connect_fail)
{
    static const uint8_t forbidden[] = { 0xc3, 0x00, 0x07, 0x10,
                                         0x00, 0x04, 0x00 };
    static const uint8_t unavailable[] = { 0xd3, 0x00, 0x03 };
    /* Success without the fields of the session. */
    static const uint8_t no_fields[] = { 0xa0, 0x00, 0x06, 0x10, 0x00, 0x04 };
    /* Packets smaller than the protocol allows. */
    static const uint8_t small_pkts[] = { 0xa0, 0x00, 0x07, 0x10,
                                          0x00, 0x00, 0xfe };
    /* A connection header that is cut short. */
    static const uint8_t bad_hdr[] = {
        0xa0, 0x00, 0x0b, 0x10, 0x00, 0x04, 0x00, 0xcb, 0x00, 0x00, 0x00,
    };
    static const struct {
        const uint8_t *rsp;
        uint16_t len;
        int status;
    } cases[] = {
        { forbidden,   sizeof forbidden,   BLE_HS_EAUTHOR  },
        { unavailable, sizeof unavailable, BLE_HS_EAGAIN   },
        { no_fields,   sizeof no_fields,   BLE_HS_EBADDATA },
        { small_pkts,  sizeof small_pkts,  BLE_HS_EBADDATA },
        { bad_hdr,     sizeof bad_hdr,     BLE_HS_EBADDATA },
    };
    struct ble_br_obex_buf buf;
    unsigned int i;
    int rc;

    /*** The server answers with something other than a session. */
    for (i = 0; i < sizeof cases / sizeof cases[0]; i++) {
        ble_br_obex_test_util_init();
        ble_br_obex_test_util_open(7);

        ble_br_obex_test_util_rx(cases[i].rsp, cases[i].len);
        TEST_ASSERT(ble_br_obex_test_connected_cnt == 1);
        TEST_ASSERT(ble_br_obex_test_connected_status == cases[i].status);
        TEST_ASSERT(ble_br_obex_test_disconnected_cnt == 0);
        ble_br_test_util_rfcomm_link_verify_tx_close(&ble_br_obex_test_link);

        rc = ble_br_obex_req_begin(&ble_br_obex_test_obex, BLE_BR_OBEX_OP_GET,
                                   0, &buf);
        TEST_ASSERT(rc == BLE_HS_ENOTCONN);
    }

    /*** The peer refuses the link. */
    ble_br_obex_test_util_init();
    rc = ble_br_obex_connect(&ble_br_obex_test_obex, 2,
                             BLE_BR_OBEX_TEST_CHANNEL, ble_br_obex_test_target,
                             sizeof ble_br_obex_test_target);
    TEST_ASSERT_FATAL(rc == 0);

    ble_br_test_util_l2cap_rx_connect_rsp(&ble_br_obex_test_chan, 2,
                                          BLE_BR_L2CAP_PSM_RFCOMM, 0x0060);
    ble_br_test_util_tx_queue_clear();
    ble_br_test_util_rfcomm_rx(
        &ble_br_obex_test_chan, BLE_BR_TEST_UTIL_RFCOMM_ADDR(0, 1),
        BLE_BR_TEST_UTIL_RFCOMM_DM | BLE_BR_TEST_UTIL_RFCOMM_PF, -1, NULL, 0);

    TEST_ASSERT(ble_br_obex_test_connected_cnt == 1);
    TEST_ASSERT(ble_br_obex_test_connected_status == BLE_HS_EREJECT);
    ble_br_test_util_l2cap_verify_tx_disconnect(&ble_br_obex_test_chan);

    /*** No connection to open the link on. */
    rc = ble_br_obex_connect(&ble_br_obex_test_obex, 3,
                             BLE_BR_OBEX_TEST_CHANNEL, ble_br_obex_test_target,
                             sizeof ble_br_obex_test_target);
    TEST_ASSERT(rc != 0);
    TEST_ASSERT(ble_br_obex_test_connected_cnt == 1);

    /*** The session is dropped before it is up. */
    ble_br_obex_test_util_init();
    ble_br_obex_test_util_open(7);
    ble_br_obex_close(&ble_br_obex_test_obex);
    ble_br_test_util_rfcomm_link_verify_tx_close(&ble_br_obex_test_link);
    TEST_ASSERT(ble_br_obex_test_connected_cnt == 0);
    TEST_ASSERT(ble_br_obex_test_util_time_advance(
                    BLE_BR_OBEX_TEST_CONNECT_TIMEOUT_MS) == BLE_HS_FOREVER);
    TEST_ASSERT(ble_br_obex_test_connected_cnt == 0);

    ble_br_test_util_verify_tx_none();
    ble_hs_test_util_assert_mbufs_freed(NULL);
}

TEST_CASE_SELF(ble_br_obex_test_segmentation)
{
    uint8_t type[300];
    uint8_t req[3 + 5 + 3 + sizeof type];
    unsigned int i;

    /* A request of three frames: 127, 127 and 57 bytes. */
    for (i = 0; i < sizeof type; i++) {
        type[i] = i;
    }
    req[0] = 0x83;
    put_be16(req + 1, sizeof req);
    req[3] = 0xcb;
    put_be32(req + 4, 1);
    req[8] = 0x42;
    put_be16(req + 9, 3 + sizeof type);
    memcpy(req + 11, type, sizeof type);

    /*** With credits for all the frames. */
    ble_br_obex_test_util_init_connected(7);

    ble_br_obex_test_util_get(type, sizeof type);
    ble_br_obex_test_util_verify_tx(req, sizeof req);
    ble_br_test_util_verify_tx_none();

    ble_br_obex_test_util_rx(ble_br_obex_test_rsp_success,
                             sizeof ble_br_obex_test_rsp_success);
    ble_br_obex_test_util_verify_rsp(1, BLE_BR_OBEX_RSP_SUCCESS, NULL, 0);

    /*** With one credit left: the frames go as the peer gives more. */
    ble_br_obex_test_util_init_connected(2);

    ble_br_obex_test_util_get(type, sizeof type);
    ble_br_obex_test_util_verify_tx(req, 127);
    ble_br_test_util_verify_tx_none();

    ble_br_test_util_rfcomm_link_rx_credits(&ble_br_obex_test_link, 1);
    ble_br_obex_test_util_verify_tx(req + 127, 127);
    ble_br_test_util_verify_tx_none();

    ble_br_test_util_rfcomm_link_rx_credits(&ble_br_obex_test_link, 3);
    ble_br_obex_test_util_verify_tx(req + 254, sizeof req - 254);
    ble_br_test_util_verify_tx_none();

    ble_br_obex_test_util_rx(ble_br_obex_test_rsp_success,
                             sizeof ble_br_obex_test_rsp_success);
    ble_br_obex_test_util_verify_rsp(1, BLE_BR_OBEX_RSP_SUCCESS, NULL, 0);

    /* The credits left are for the next request. */
    ble_br_obex_test_util_get_a();

    /*** The server answers a request it did not get all of: the peer
     * keeps the credits for the frames that are left.
     */
    ble_br_obex_test_util_init_connected(2);

    ble_br_obex_test_util_get(type, sizeof type);
    ble_br_obex_test_util_verify_tx(req, 127);
    ble_br_test_util_verify_tx_none();

    ble_br_obex_test_util_rx(ble_br_obex_test_rsp_success,
                             sizeof ble_br_obex_test_rsp_success);
    TEST_ASSERT(ble_br_obex_test_rsp_cnt == 0);
    TEST_ASSERT(ble_br_obex_test_disconnected_cnt == 1);
    TEST_ASSERT(ble_br_obex_test_disconnected_status == BLE_HS_EBADDATA);
    ble_br_test_util_tx_queue_clear();

    /* Nothing of the request is left for the next session. */
    ble_br_obex_test_connected_cnt = 0;
    ble_br_obex_test_util_open(7);
    ble_br_obex_test_util_rx(ble_br_obex_test_connect_rsp,
                             sizeof ble_br_obex_test_connect_rsp);
    TEST_ASSERT(ble_br_obex_test_connected_cnt == 1);
    ble_br_obex_test_util_get_a();

    /*** The peer never gives the credits. */
    ble_br_obex_test_util_init_connected(2);

    ble_br_obex_test_util_get(type, sizeof type);
    ble_br_obex_test_util_verify_tx(req, 127);

    ble_br_obex_test_util_time_advance(BLE_BR_OBEX_TEST_RSP_TIMEOUT_MS);
    TEST_ASSERT(ble_br_obex_test_disconnected_cnt == 1);
    TEST_ASSERT(ble_br_obex_test_disconnected_status == BLE_HS_ETIMEOUT);
    ble_br_test_util_tx_queue_clear();

    ble_hs_test_util_assert_mbufs_freed(NULL);
}

TEST_CASE_SELF(ble_br_obex_test_reassembly)
{
    /* Continue, with a body of "abcd". */
    static const uint8_t rsp[] = {
        0x90, 0x00, 0x0a, 0x48, 0x00, 0x07, 'a', 'b', 'c', 'd',
    };
    /* The same, then success with the end of the body, "ef". */
    static const uint8_t rsp_two[] = {
        0x90, 0x00, 0x0a, 0x48, 0x00, 0x07, 'a',  'b', 'c',
        'd',  0xa0, 0x00, 0x08, 0x49, 0x00, 0x05, 'e', 'f',
    };
    uint8_t big[512];
    unsigned int i;

    ble_br_obex_test_util_init_connected(7);
    ble_br_test_util_rfcomm_link_rx_credits(&ble_br_obex_test_link, 100);

    /*** A response in three frames; the first one has a part of the
     * length only.
     */
    ble_br_obex_test_util_get_a();

    ble_br_obex_test_util_rx(rsp, 2);
    ble_br_obex_test_util_rx(rsp + 2, 3);
    TEST_ASSERT(ble_br_obex_test_rsp_cnt == 0);
    ble_br_test_util_verify_tx_none();
    ble_br_obex_test_util_rx(rsp + 5, sizeof rsp - 5);

    ble_br_obex_test_util_verify_rsp(1, BLE_BR_OBEX_RSP_CONTINUE, rsp + 3,
                                     sizeof rsp - 3);
    ble_br_obex_test_util_verify_tx(ble_br_obex_test_get_next_req,
                                    sizeof ble_br_obex_test_get_next_req);

    /*** A byte at a time. */
    for (i = 0; i < sizeof rsp; i++) {
        TEST_ASSERT(ble_br_obex_test_rsp_cnt == 1);
        ble_br_obex_test_util_rx(rsp + i, 1);
    }
    ble_br_obex_test_util_verify_rsp(2, BLE_BR_OBEX_RSP_CONTINUE, rsp + 3,
                                     sizeof rsp - 3);
    ble_br_obex_test_util_verify_tx(ble_br_obex_test_get_next_req,
                                    sizeof ble_br_obex_test_get_next_req);

    /*** Two responses in a frame: the second one is for the request the
     * first one has the host send.
     */
    ble_br_obex_test_util_rx(rsp_two, sizeof rsp_two);
    ble_br_obex_test_util_verify_rsp(4, BLE_BR_OBEX_RSP_SUCCESS, rsp_two + 13,
                                     sizeof rsp_two - 13);
    ble_br_obex_test_util_verify_tx(ble_br_obex_test_get_next_req,
                                    sizeof ble_br_obex_test_get_next_req);
    ble_br_test_util_verify_tx_none();

    /*** A response as long as a packet may be, in five frames. */
    memset(big, 0x5a, sizeof big);
    big[0] = 0xa0;
    put_be16(big + 1, sizeof big);
    big[3] = 0x49;
    put_be16(big + 4, sizeof big - 3);

    ble_br_obex_test_util_get_a();
    ble_br_obex_test_util_rx(big, sizeof big);
    ble_br_obex_test_util_verify_rsp(5, BLE_BR_OBEX_RSP_SUCCESS, big + 3,
                                     sizeof big - 3);

    TEST_ASSERT(ble_br_obex_test_disconnected_cnt == 0);
    ble_br_test_util_verify_tx_none();

    /*** A response the host did not ask for, from its first byte: the
     * server is out of step, and the session ends.
     */
    ble_br_obex_test_util_rx(rsp, 1);
    TEST_ASSERT(ble_br_obex_test_rsp_cnt == 5);
    ble_br_obex_test_util_verify_failed(BLE_HS_EBADDATA);

    /*** Two responses in a frame, the second of which nothing asked for. */
    ble_br_obex_test_util_init_connected(7);
    ble_br_obex_test_util_get_a();

    memcpy(big, ble_br_obex_test_rsp_success, 3);
    memcpy(big + 3, ble_br_obex_test_rsp_success, 3);
    ble_br_obex_test_util_rx(big, 6);
    ble_br_obex_test_util_verify_rsp(1, BLE_BR_OBEX_RSP_SUCCESS, NULL, 0);
    ble_br_obex_test_util_verify_failed(BLE_HS_EBADDATA);

    ble_hs_test_util_assert_mbufs_freed(NULL);
}

TEST_CASE_SELF(ble_br_obex_test_malformed)
{
    /* A packet one byte longer than the host accepts. */
    static const uint8_t too_long[] = { 0xa0, 0x02, 0x01 };
    /* A packet shorter than its own length field. */
    static const uint8_t too_short[] = { 0xa0, 0x00, 0x02, 0x00, 0x00 };
    /* A body that claims more bytes than the packet has. */
    static const uint8_t bad_body[] = {
        0xa0, 0x00, 0x08, 0x48, 0x00, 0x06, 'a', 'b',
    };
    /* A header cut after its identifier. */
    static const uint8_t cut_hdr[] = { 0x90, 0x00, 0x04, 0xcb };
    /* A name with half a character. */
    static const uint8_t odd_name[] = { 0xa0, 0x00, 0x07, 0x01, 0x00, 0x04, 'a' };
    static const struct {
        const uint8_t *rsp;
        uint16_t len;
    } cases[] = {
        { too_long,  sizeof too_long  },
        { too_short, sizeof too_short },
        { bad_body,  sizeof bad_body  },
        { cut_hdr,   sizeof cut_hdr   },
        { odd_name,  sizeof odd_name  },
    };
    struct ble_br_obex_buf buf;
    unsigned int i;
    int rc;

    for (i = 0; i < sizeof cases / sizeof cases[0]; i++) {
        ble_br_obex_test_util_init_connected(7);
        ble_br_obex_test_util_get_a();

        ble_br_obex_test_util_rx(cases[i].rsp, cases[i].len);
        TEST_ASSERT(ble_br_obex_test_rsp_cnt == 0);
        ble_br_obex_test_util_verify_failed(BLE_HS_EBADDATA);

        rc = ble_br_obex_req_begin(&ble_br_obex_test_obex, BLE_BR_OBEX_OP_GET,
                                   0, &buf);
        TEST_ASSERT(rc == BLE_HS_ENOTCONN);
    }

    /*** With no request in course either. */
    ble_br_obex_test_util_init_connected(7);
    ble_br_obex_test_util_rx(too_long, sizeof too_long);
    ble_br_obex_test_util_verify_failed(BLE_HS_EBADDATA);

    ble_hs_test_util_assert_mbufs_freed(NULL);
}

TEST_CASE_SELF(ble_br_obex_test_get)
{
    /* Continue, with the length of the object and its first bytes. */
    static const uint8_t rsp1[] = {
        0x90, 0x00, 0x0d, 0xc3, 0x00, 0x00, 0x00,
        0x06, 0x48, 0x00, 0x05, 'a',  'b',
    };
    static const uint8_t rsp2[] = { 0x90, 0x00, 0x08, 0x48,
                                    0x00, 0x05, 'c',  'd' };
    static const uint8_t rsp3[] = { 0xa0, 0x00, 0x08, 0x49,
                                    0x00, 0x05, 'e',  'f' };
    static const uint8_t not_found[] = { 0xc4, 0x00, 0x03 };

    ble_br_obex_test_util_init_connected(7);
    ble_br_test_util_rfcomm_link_rx_credits(&ble_br_obex_test_link, 100);

    /*** An object that comes in three responses. */
    ble_br_obex_test_util_get_a();

    ble_br_obex_test_util_rx(rsp1, sizeof rsp1);
    ble_br_obex_test_util_verify_rsp(1, BLE_BR_OBEX_RSP_CONTINUE, rsp1 + 3,
                                     sizeof rsp1 - 3);
    ble_br_obex_test_util_verify_tx(ble_br_obex_test_get_next_req,
                                    sizeof ble_br_obex_test_get_next_req);
    ble_br_test_util_verify_tx_none();

    ble_br_obex_test_util_rx(rsp2, sizeof rsp2);
    ble_br_obex_test_util_verify_rsp(2, BLE_BR_OBEX_RSP_CONTINUE, rsp2 + 3,
                                     sizeof rsp2 - 3);
    ble_br_obex_test_util_verify_tx(ble_br_obex_test_get_next_req,
                                    sizeof ble_br_obex_test_get_next_req);
    ble_br_test_util_verify_tx_none();

    ble_br_obex_test_util_rx(rsp3, sizeof rsp3);
    ble_br_obex_test_util_verify_rsp(3, BLE_BR_OBEX_RSP_SUCCESS, rsp3 + 3,
                                     sizeof rsp3 - 3);
    ble_br_test_util_verify_tx_none();

    /*** An object the server does not have. */
    ble_br_obex_test_util_get_a();
    ble_br_obex_test_util_rx(not_found, sizeof not_found);
    ble_br_obex_test_util_verify_rsp(4, BLE_BR_OBEX_RSP_NOT_FOUND, NULL, 0);
    ble_br_test_util_verify_tx_none();

    /* The session is still there. */
    ble_br_obex_test_util_get_a();

    TEST_ASSERT(ble_br_obex_test_disconnected_cnt == 0);
    ble_hs_test_util_assert_mbufs_freed(NULL);
}

TEST_CASE_SELF(ble_br_obex_test_rsp_status)
{
    TEST_ASSERT(ble_br_obex_rsp_status(0xa0) == 0);
    TEST_ASSERT(ble_br_obex_rsp_status(0xc0) == BLE_HS_EINVAL);
    TEST_ASSERT(ble_br_obex_rsp_status(0xc1) == BLE_HS_EAUTHEN);
    TEST_ASSERT(ble_br_obex_rsp_status(0xc3) == BLE_HS_EAUTHOR);
    TEST_ASSERT(ble_br_obex_rsp_status(0xc4) == BLE_HS_ENOENT);
    TEST_ASSERT(ble_br_obex_rsp_status(0xd1) == BLE_HS_ENOTSUP);
    TEST_ASSERT(ble_br_obex_rsp_status(0xd3) == BLE_HS_EAGAIN);

    /* The rest, and the codes that are not final, are refusals. */
    TEST_ASSERT(ble_br_obex_rsp_status(0x90) == BLE_HS_EREJECT);
    TEST_ASSERT(ble_br_obex_rsp_status(0xd0) == BLE_HS_EREJECT);
    TEST_ASSERT(ble_br_obex_rsp_status(0x20) == BLE_HS_EREJECT);
}

TEST_CASE_SELF(ble_br_obex_test_abort)
{
    static const uint8_t rsp[] = { 0x90, 0x00, 0x08, 0x48, 0x00, 0x05, 'a', 'b' };
    static const uint8_t rsp_end[] = { 0xa0, 0x00, 0x08, 0x49,
                                       0x00, 0x05, 'c',  'd' };
    static const uint8_t refused[] = { 0xd0, 0x00, 0x03 };
    int rc;

    ble_br_obex_test_util_init_connected(7);
    ble_br_test_util_rfcomm_link_rx_credits(&ble_br_obex_test_link, 100);

    /* Nothing to stop. */
    rc = ble_br_obex_abort(&ble_br_obex_test_obex);
    TEST_ASSERT(rc == BLE_HS_EINVAL);

    /*** The request goes when it is the turn of the client, and what the
     * server sends meanwhile is dropped.
     */
    ble_br_obex_test_util_get_a();
    ble_br_obex_test_util_rx(rsp, sizeof rsp);
    TEST_ASSERT(ble_br_obex_test_rsp_cnt == 1);
    ble_br_obex_test_util_verify_tx(ble_br_obex_test_get_next_req,
                                    sizeof ble_br_obex_test_get_next_req);

    rc = ble_br_obex_abort(&ble_br_obex_test_obex);
    TEST_ASSERT(rc == 0);
    rc = ble_br_obex_abort(&ble_br_obex_test_obex);
    TEST_ASSERT(rc == 0);
    ble_br_test_util_verify_tx_none();

    ble_br_obex_test_util_rx(rsp, sizeof rsp);
    TEST_ASSERT(ble_br_obex_test_rsp_cnt == 1);
    ble_br_obex_test_util_verify_tx(ble_br_obex_test_abort_req,
                                    sizeof ble_br_obex_test_abort_req);
    ble_br_test_util_verify_tx_none();

    rc = ble_br_obex_abort(&ble_br_obex_test_obex);
    TEST_ASSERT(rc == BLE_HS_EINVAL);

    ble_br_obex_test_util_rx(ble_br_obex_test_rsp_success,
                             sizeof ble_br_obex_test_rsp_success);
    ble_br_obex_test_util_verify_rsp(2, BLE_BR_OBEX_RSP_SUCCESS, NULL, 0);

    /*** The object ends before the request can go. */
    ble_br_obex_test_util_get_a();
    rc = ble_br_obex_abort(&ble_br_obex_test_obex);
    TEST_ASSERT(rc == 0);

    ble_br_obex_test_util_rx(rsp_end, sizeof rsp_end);
    ble_br_obex_test_util_verify_rsp(3, BLE_BR_OBEX_RSP_SUCCESS, rsp_end + 3,
                                     sizeof rsp_end - 3);
    ble_br_test_util_verify_tx_none();

    /* The next object is not stopped. */
    ble_br_obex_test_util_get_a();
    ble_br_obex_test_util_rx(rsp, sizeof rsp);
    TEST_ASSERT(ble_br_obex_test_rsp_cnt == 4);
    ble_br_obex_test_util_verify_tx(ble_br_obex_test_get_next_req,
                                    sizeof ble_br_obex_test_get_next_req);

    /*** The server refuses: the session ends. */
    rc = ble_br_obex_abort(&ble_br_obex_test_obex);
    TEST_ASSERT(rc == 0);
    ble_br_obex_test_util_rx(rsp, sizeof rsp);
    ble_br_obex_test_util_verify_tx(ble_br_obex_test_abort_req,
                                    sizeof ble_br_obex_test_abort_req);

    ble_br_obex_test_util_rx(refused, sizeof refused);
    TEST_ASSERT(ble_br_obex_test_rsp_cnt == 4);
    ble_br_obex_test_util_verify_failed(BLE_HS_EREJECT);

    ble_hs_test_util_assert_mbufs_freed(NULL);
}

TEST_CASE_SELF(ble_br_obex_test_timeout)
{
    int32_t ticks;

    /*** The server does not answer the request for a session. */
    ble_br_obex_test_util_init();
    ble_br_obex_test_util_open(7);

    ticks = ble_br_obex_test_util_time_advance(
        BLE_BR_OBEX_TEST_CONNECT_TIMEOUT_MS - 1000);
    TEST_ASSERT(ticks == (int32_t)ble_npl_time_ms_to_ticks32(1000));
    TEST_ASSERT(ble_br_obex_test_connected_cnt == 0);
    ble_br_test_util_verify_tx_none();

    ticks = ble_br_obex_test_util_time_advance(1000);
    TEST_ASSERT(ticks == BLE_HS_FOREVER);
    TEST_ASSERT(ble_br_obex_test_connected_cnt == 1);
    TEST_ASSERT(ble_br_obex_test_connected_status == BLE_HS_ETIMEOUT);
    TEST_ASSERT(ble_br_obex_test_disconnected_cnt == 0);
    ble_br_test_util_rfcomm_link_verify_tx_close(&ble_br_obex_test_link);

    /*** The server does not answer a request. */
    ble_br_obex_test_util_init_connected(7);

    /* Nothing to wait for. */
    TEST_ASSERT(ble_br_obex_test_util_time_advance(
                    BLE_BR_OBEX_TEST_CONNECT_TIMEOUT_MS) == BLE_HS_FOREVER);

    ble_br_obex_test_util_get_a();
    ticks = ble_br_obex_test_util_time_advance(BLE_BR_OBEX_TEST_RSP_TIMEOUT_MS - 1000);
    TEST_ASSERT(ticks == (int32_t)ble_npl_time_ms_to_ticks32(1000));
    TEST_ASSERT(ble_br_obex_test_disconnected_cnt == 0);

    ticks = ble_br_obex_test_util_time_advance(1000);
    TEST_ASSERT(ticks == BLE_HS_FOREVER);
    TEST_ASSERT(ble_br_obex_test_rsp_cnt == 0);
    ble_br_obex_test_util_verify_failed(BLE_HS_ETIMEOUT);

    /*** Each response gives the server its time again. */
    ble_br_obex_test_util_init_connected(7);
    ble_br_obex_test_util_get_a();

    ble_br_obex_test_util_time_advance(BLE_BR_OBEX_TEST_RSP_TIMEOUT_MS - 1000);
    ble_br_obex_test_util_rx("\x90\x00\x03", 3);
    ble_br_obex_test_util_verify_tx(ble_br_obex_test_get_next_req,
                                    sizeof ble_br_obex_test_get_next_req);

    ble_br_obex_test_util_time_advance(BLE_BR_OBEX_TEST_RSP_TIMEOUT_MS - 1000);
    TEST_ASSERT(ble_br_obex_test_disconnected_cnt == 0);
    ble_br_obex_test_util_time_advance(1000);
    ble_br_obex_test_util_verify_failed(BLE_HS_ETIMEOUT);

    ble_hs_test_util_assert_mbufs_freed(NULL);
}

TEST_CASE_SELF(ble_br_obex_test_disconnect)
{
    int rc;

    /*** The client ends the session, then the link. */
    ble_br_obex_test_util_init_connected(7);

    rc = ble_br_obex_disconnect(&ble_br_obex_test_obex);
    TEST_ASSERT(rc == 0);
    ble_br_obex_test_util_verify_tx(ble_br_obex_test_disconnect_req,
                                    sizeof ble_br_obex_test_disconnect_req);
    ble_br_test_util_verify_tx_none();
    TEST_ASSERT(ble_br_obex_test_disconnected_cnt == 0);

    rc = ble_br_obex_disconnect(&ble_br_obex_test_obex);
    TEST_ASSERT(rc == BLE_HS_ENOTCONN);

    ble_br_obex_test_util_rx(ble_br_obex_test_rsp_success,
                             sizeof ble_br_obex_test_rsp_success);
    ble_br_obex_test_util_verify_failed(BLE_HS_EDONE);

    /*** The server does not answer. */
    ble_br_obex_test_util_init_connected(7);

    rc = ble_br_obex_disconnect(&ble_br_obex_test_obex);
    TEST_ASSERT(rc == 0);
    ble_br_obex_test_util_verify_tx(ble_br_obex_test_disconnect_req,
                                    sizeof ble_br_obex_test_disconnect_req);

    ble_br_obex_test_util_time_advance(BLE_BR_OBEX_TEST_RSP_TIMEOUT_MS);
    ble_br_obex_test_util_verify_failed(BLE_HS_ETIMEOUT);

    /*** The peer closes the link; a request waits for its response. */
    ble_br_obex_test_util_init_connected(7);
    ble_br_obex_test_util_get_a();

    ble_br_test_util_rfcomm_rx(
        &ble_br_obex_test_chan,
        BLE_BR_TEST_UTIL_RFCOMM_ADDR(BLE_BR_OBEX_TEST_DLCI, 0),
        BLE_BR_TEST_UTIL_RFCOMM_DISC | BLE_BR_TEST_UTIL_RFCOMM_PF, -1, NULL, 0);
    ble_br_test_util_tx_queue_clear();

    TEST_ASSERT(ble_br_obex_test_disconnected_cnt == 1);
    TEST_ASSERT(ble_br_obex_test_disconnected_status == BLE_HS_ENOTCONN);
    TEST_ASSERT(ble_br_obex_test_rsp_cnt == 0);

    /* Nothing is left to time out. */
    TEST_ASSERT(ble_br_obex_test_util_time_advance(BLE_BR_OBEX_TEST_RSP_TIMEOUT_MS) ==
                BLE_HS_FOREVER);
    TEST_ASSERT(ble_br_obex_test_disconnected_cnt == 1);

    /*** The connection is lost. */
    ble_br_obex_test_util_init_connected(7);
    ble_br_obex_test_util_get_a();

    ble_hs_test_util_hci_rx_disconn_complete_event(2, 0, BLE_ERR_CONN_SPVN_TMO);
    TEST_ASSERT(ble_br_obex_test_disconnected_cnt == 1);
    TEST_ASSERT(ble_br_obex_test_disconnected_status == BLE_HS_ENOTCONN);
    ble_br_test_util_verify_tx_none();

    /*** The owner drops the session: it is not told. */
    ble_br_obex_test_util_init_connected(7);
    ble_br_obex_test_util_get_a();

    ble_br_obex_close(&ble_br_obex_test_obex);
    ble_br_test_util_rfcomm_link_verify_tx_close(&ble_br_obex_test_link);
    TEST_ASSERT(ble_br_obex_test_disconnected_cnt == 0);
    TEST_ASSERT(ble_br_obex_test_util_time_advance(BLE_BR_OBEX_TEST_RSP_TIMEOUT_MS) ==
                BLE_HS_FOREVER);
    TEST_ASSERT(ble_br_obex_test_disconnected_cnt == 0);

    ble_hs_test_util_assert_mbufs_freed(NULL);
}

TEST_CASE_SELF(ble_br_obex_test_srm_rfcomm)
{
    /* Continue, with the single response mode enabled. */
    static const uint8_t rsp1[] = {
        0x90, 0x00, 0x0a, 0x97, 0x01, 0x48, 0x00, 0x05, 'a', 'b',
    };
    static const uint8_t rsp2[] = { 0xa0, 0x00, 0x08, 0x49,
                                    0x00, 0x05, 'c',  'd' };

    ble_br_obex_test_util_init_connected(7);
    ble_br_test_util_rfcomm_link_rx_credits(&ble_br_obex_test_link, 100);

    /*** The mode is not for RFCOMM: the request does not ask for it, and
     *   each response is asked for, whatever the server tells.
     */
    ble_br_obex_test_util_get_a();

    ble_br_obex_test_util_rx(rsp1, sizeof rsp1);
    ble_br_obex_test_util_verify_rsp(1, BLE_BR_OBEX_RSP_CONTINUE, rsp1 + 3,
                                     sizeof rsp1 - 3);
    ble_br_obex_test_util_verify_tx(ble_br_obex_test_get_next_req,
                                    sizeof ble_br_obex_test_get_next_req);
    ble_br_test_util_verify_tx_none();

    ble_br_obex_test_util_rx(rsp2, sizeof rsp2);
    ble_br_obex_test_util_verify_rsp(2, BLE_BR_OBEX_RSP_SUCCESS, rsp2 + 3,
                                     sizeof rsp2 - 3);
    ble_br_test_util_verify_tx_none();

    TEST_ASSERT(ble_br_obex_test_disconnected_cnt == 0);
    ble_hs_test_util_assert_mbufs_freed(NULL);
}

TEST_CASE_SELF(ble_br_obex_test_flow_control)
{
    /* Continue, with a body of "ab"; success with its end, "cd". */
    static const uint8_t rsp1[] = {
        0x90, 0x00, 0x08, 0x48, 0x00, 0x05, 'a', 'b',
    };
    static const uint8_t rsp2[] = {
        0xa0, 0x00, 0x08, 0x49, 0x00, 0x05, 'c', 'd',
    };
    int rc;

    ble_br_obex_test_util_init_connected(7);
    ble_br_test_util_rfcomm_link_rx_credits(&ble_br_obex_test_link, 100);

    rc = ble_br_obex_next(&ble_br_obex_test_obex);
    TEST_ASSERT(rc == BLE_HS_EINVAL);

    /*** The owner asks for each part of the object: nothing is sent, and
     * the server is given no time limit, until it does.
     */
    ble_br_obex_set_flow_control(&ble_br_obex_test_obex, true);
    ble_br_obex_test_util_get_a();

    rc = ble_br_obex_next(&ble_br_obex_test_obex);
    TEST_ASSERT(rc == BLE_HS_EINVAL);

    ble_br_obex_test_util_rx(rsp1, sizeof rsp1);
    ble_br_obex_test_util_verify_rsp(1, BLE_BR_OBEX_RSP_CONTINUE, rsp1 + 3,
                                     sizeof rsp1 - 3);
    ble_br_test_util_verify_tx_none();

    TEST_ASSERT(ble_br_obex_test_util_time_advance(
                    2 * BLE_BR_OBEX_TEST_RSP_TIMEOUT_MS) == BLE_HS_FOREVER);
    TEST_ASSERT(ble_br_obex_test_disconnected_cnt == 0);

    rc = ble_br_obex_disconnect(&ble_br_obex_test_obex);
    TEST_ASSERT(rc == BLE_HS_EBUSY);

    rc = ble_br_obex_next(&ble_br_obex_test_obex);
    TEST_ASSERT(rc == 0);
    ble_br_obex_test_util_verify_tx(ble_br_obex_test_get_next_req,
                                    sizeof ble_br_obex_test_get_next_req);
    ble_br_test_util_verify_tx_none();
    rc = ble_br_obex_next(&ble_br_obex_test_obex);
    TEST_ASSERT(rc == BLE_HS_EINVAL);

    /* The server has its time limit again. */
    TEST_ASSERT(ble_br_obex_test_util_time_advance(1000) ==
                (int32_t)ble_npl_time_ms_to_ticks32(
                    BLE_BR_OBEX_TEST_RSP_TIMEOUT_MS - 1000));

    ble_br_obex_test_util_rx(rsp2, sizeof rsp2);
    ble_br_obex_test_util_verify_rsp(2, BLE_BR_OBEX_RSP_SUCCESS, rsp2 + 3,
                                     sizeof rsp2 - 3);
    ble_br_test_util_verify_tx_none();
    rc = ble_br_obex_next(&ble_br_obex_test_obex);
    TEST_ASSERT(rc == BLE_HS_EINVAL);

    /*** The owner stops the object it holds: the server is told at once. */
    ble_br_obex_test_util_get_a();
    ble_br_obex_test_util_rx(rsp1, sizeof rsp1);
    TEST_ASSERT(ble_br_obex_test_rsp_cnt == 3);
    ble_br_test_util_verify_tx_none();

    rc = ble_br_obex_abort(&ble_br_obex_test_obex);
    TEST_ASSERT(rc == 0);
    ble_br_obex_test_util_verify_tx(ble_br_obex_test_abort_req,
                                    sizeof ble_br_obex_test_abort_req);
    ble_br_test_util_verify_tx_none();
    rc = ble_br_obex_next(&ble_br_obex_test_obex);
    TEST_ASSERT(rc == BLE_HS_EINVAL);

    ble_br_obex_test_util_rx(ble_br_obex_test_rsp_success,
                             sizeof ble_br_obex_test_rsp_success);
    ble_br_obex_test_util_verify_rsp(4, BLE_BR_OBEX_RSP_SUCCESS, NULL, 0);

    /*** The owner stops the object as the server sends a part of it: the
     * server is told in place of the request for the next part.
     */
    ble_br_obex_test_util_get_a();
    rc = ble_br_obex_abort(&ble_br_obex_test_obex);
    TEST_ASSERT(rc == 0);
    ble_br_test_util_verify_tx_none();

    ble_br_obex_test_util_rx(rsp1, sizeof rsp1);
    TEST_ASSERT(ble_br_obex_test_rsp_cnt == 4);
    ble_br_obex_test_util_verify_tx(ble_br_obex_test_abort_req,
                                    sizeof ble_br_obex_test_abort_req);
    ble_br_obex_test_util_rx(ble_br_obex_test_rsp_success,
                             sizeof ble_br_obex_test_rsp_success);
    ble_br_obex_test_util_verify_rsp(5, BLE_BR_OBEX_RSP_SUCCESS, NULL, 0);

    /*** The session asks for each part itself again. */
    ble_br_obex_set_flow_control(&ble_br_obex_test_obex, false);
    ble_br_obex_test_util_get_a();
    ble_br_obex_test_util_rx(rsp1, sizeof rsp1);
    ble_br_obex_test_util_verify_tx(ble_br_obex_test_get_next_req,
                                    sizeof ble_br_obex_test_get_next_req);
    ble_br_obex_test_util_rx(rsp2, sizeof rsp2);
    TEST_ASSERT(ble_br_obex_test_rsp_cnt == 7);
    ble_br_test_util_verify_tx_none();
    TEST_ASSERT(ble_br_obex_test_disconnected_cnt == 0);

    /*** The server sends more than it was asked for: what the owner holds
     * stays as it is, and the session ends.
     */
    ble_br_obex_set_flow_control(&ble_br_obex_test_obex, true);
    ble_br_obex_test_util_get_a();
    ble_br_obex_test_util_rx(rsp1, sizeof rsp1);
    TEST_ASSERT(ble_br_obex_test_rsp_cnt == 8);

    ble_br_obex_test_util_rx(rsp2, 1);
    TEST_ASSERT(ble_br_obex_test_rsp_cnt == 8);
    ble_br_obex_test_util_verify_failed(BLE_HS_EBADDATA);

    ble_hs_test_util_assert_mbufs_freed(NULL);
}

TEST_CASE_SELF(ble_br_obex_test_empty_rsp)
{
    /* Continue, with nothing, with a body of no bytes and with one of "ab". */
    static const uint8_t rsp_none[] = { 0x90, 0x00, 0x03 };
    static const uint8_t rsp_empty[] = { 0x90, 0x00, 0x06, 0x48, 0x00, 0x03 };
    static const uint8_t rsp_body[] = {
        0x90, 0x00, 0x08, 0x48, 0x00, 0x05, 'a', 'b',
    };
    int i;

    ble_br_obex_test_util_init_connected(7);
    ble_br_test_util_rfcomm_link_rx_credits(&ble_br_obex_test_link, 100);

    /*** The server may answer with nothing of the object 16 times in a
     * row; a part of it starts the count again.
     */
    ble_br_obex_test_util_get_a();
    for (i = 0; i < 16; i++) {
        ble_br_obex_test_util_rx(i % 2 ? rsp_none : rsp_empty,
                                 i % 2 ? sizeof rsp_none : sizeof rsp_empty);
        ble_br_obex_test_util_verify_tx(ble_br_obex_test_get_next_req,
                                        sizeof ble_br_obex_test_get_next_req);
    }
    ble_br_obex_test_util_rx(rsp_body, sizeof rsp_body);
    ble_br_obex_test_util_verify_tx(ble_br_obex_test_get_next_req,
                                    sizeof ble_br_obex_test_get_next_req);
    for (i = 0; i < 16; i++) {
        ble_br_obex_test_util_rx(rsp_none, sizeof rsp_none);
        ble_br_obex_test_util_verify_tx(ble_br_obex_test_get_next_req,
                                        sizeof ble_br_obex_test_get_next_req);
    }
    TEST_ASSERT(ble_br_obex_test_rsp_cnt == 33);
    TEST_ASSERT(ble_br_obex_test_disconnected_cnt == 0);

    /*** Once more, and the server is let go. */
    ble_br_obex_test_util_rx(rsp_none, sizeof rsp_none);
    TEST_ASSERT(ble_br_obex_test_rsp_cnt == 33);
    ble_br_obex_test_util_verify_failed(BLE_HS_EBADDATA);

    /*** Each object has its own count. */
    ble_br_obex_test_util_init_connected(7);
    ble_br_test_util_rfcomm_link_rx_credits(&ble_br_obex_test_link, 100);

    for (i = 0; i < 2; i++) {
        ble_br_obex_test_util_get_a();
        ble_br_obex_test_util_rx(rsp_none, sizeof rsp_none);
        ble_br_obex_test_util_verify_tx(ble_br_obex_test_get_next_req,
                                        sizeof ble_br_obex_test_get_next_req);
        ble_br_obex_test_obex.empty_cnt = 16;
        ble_br_obex_test_util_rx(ble_br_obex_test_rsp_success,
                                 sizeof ble_br_obex_test_rsp_success);
    }
    TEST_ASSERT(ble_br_obex_test_rsp_cnt == 4);
    TEST_ASSERT(ble_br_obex_test_disconnected_cnt == 0);

    ble_br_test_util_verify_tx_none();
    ble_hs_test_util_assert_mbufs_freed(NULL);
}

#if MYNEWT_VAL(BLE_BREDR_L2CAP_ERTM)

/* Where the service of the peer is over L2CAP. */
#define BLE_BR_OBEX_TEST_PSM 0x1005

/* GET for an object of type "a" that asks for the single response mode. */
static const uint8_t ble_br_obex_test_l2cap_get_req[] = {
    0x83, 0x00, 0x0f, 0xcb, 0x00, 0x00, 0x00, 0x01,
    0x97, 0x01, 0x42, 0x00, 0x05, 'a',  0x00,
};

/* Continue with the first bytes of an object: the mode is enabled. */
static const uint8_t ble_br_obex_test_l2cap_rsp_srm[] = {
    0x90, 0x00, 0x0a, 0x97, 0x01, 0x48, 0x00, 0x05, 'a', 'b',
};
/* Continue with more of it, and success with its end. */
static const uint8_t ble_br_obex_test_l2cap_rsp_more[] = {
    0x90, 0x00, 0x08, 0x48, 0x00, 0x05, 'c', 'd',
};
static const uint8_t ble_br_obex_test_l2cap_rsp_end[] = {
    0xa0, 0x00, 0x08, 0x49, 0x00, 0x05, 'e', 'f',
};

static const struct ble_br_test_util_ertm_cfg ble_br_obex_test_ertm_cfg = {
    .tx_window = 4,
    .max_transmit = 3,
    .mps = 672,
    .info = 1,
};

static struct ble_br_test_util_ertm ble_br_obex_test_ertm;

/**
 * Receives a packet of the server and verifies what the host sends on it:
 * the given request, or an acknowledgement if there is none.
 */
static void
ble_br_obex_test_util_l2cap_rx(const void *data, uint16_t len, const void *req,
                               uint16_t req_len)
{
    struct ble_br_test_util_ertm *ertm = &ble_br_obex_test_ertm;
    const uint8_t *sdu;
    uint16_t sdu_len;

    ble_br_test_util_ertm_rx_sdu(ertm, data, len);

    if (req != NULL) {
        sdu = ble_br_test_util_ertm_verify_tx_sdu(ertm, &sdu_len);
        TEST_ASSERT_FATAL(sdu_len == req_len);
        TEST_ASSERT(memcmp(sdu, req, req_len) == 0);
    } else {
        ble_br_test_util_ertm_verify_tx_sframe(ertm, BLE_BR_TEST_UTIL_ERTM_RR,
                                               ertm->tx_seq, 0, 0);
    }
    ble_br_test_util_verify_tx_none();
}

static void
ble_br_obex_test_util_l2cap_verify_tx(const void *data, uint16_t len)
{
    const uint8_t *sdu;
    uint16_t sdu_len;

    sdu = ble_br_test_util_ertm_verify_tx_sdu(&ble_br_obex_test_ertm, &sdu_len);
    TEST_ASSERT_FATAL(sdu_len == len);
    TEST_ASSERT(memcmp(sdu, data, len) == 0);
    ble_br_test_util_verify_tx_none();
}

/**
 * Has the host open a channel to the service of the peer, on which it asks
 * for a session.
 */
static void
ble_br_obex_test_util_l2cap_open(void)
{
    struct ble_br_test_util_chan chan;
    int rc;

    rc = ble_br_obex_connect_l2cap(&ble_br_obex_test_obex, 2,
                                   BLE_BR_OBEX_TEST_PSM, ble_br_obex_test_target,
                                   sizeof ble_br_obex_test_target);
    TEST_ASSERT_FATAL(rc == 0);

    ble_br_test_util_l2cap_rx_conn_rsp(&chan, 2, BLE_BR_OBEX_TEST_PSM, 0x0060);
    ble_br_test_util_ertm_config(&ble_br_obex_test_ertm, &chan,
                                 &ble_br_obex_test_ertm_cfg, 0);
    TEST_ASSERT(ble_br_obex_test_connected_cnt == 0);
}

/**
 * Starts the host and opens a session over L2CAP, connection 1 of the
 * server.
 */
static void
ble_br_obex_test_util_l2cap_init_connected(void)
{
    ble_br_obex_test_util_init();
    ble_br_obex_test_util_l2cap_open();

    ble_br_obex_test_util_l2cap_verify_tx(ble_br_obex_test_connect_req,
                                          sizeof ble_br_obex_test_connect_req);
    ble_br_obex_test_util_l2cap_rx(ble_br_obex_test_connect_rsp,
                                   sizeof ble_br_obex_test_connect_rsp, NULL, 0);
    TEST_ASSERT_FATAL(ble_br_obex_test_connected_cnt == 1);
    TEST_ASSERT(ble_br_obex_test_connected_status == 0);
    TEST_ASSERT(ble_br_obex_test_obex.transport == BLE_BR_OBEX_TRANSPORT_L2CAP);
}

/**
 * Sends a GET for an object of type "a", and verifies it asks for the
 * single response mode.
 */
static void
ble_br_obex_test_util_l2cap_get_a(void)
{
    ble_br_obex_test_util_get("a", 2);
    ble_br_obex_test_util_l2cap_verify_tx(ble_br_obex_test_l2cap_get_req,
                                          sizeof ble_br_obex_test_l2cap_get_req);
}

/**
 * Verifies the session ended with the specified status, and that the host
 * closed the channel.
 */
static void
ble_br_obex_test_util_l2cap_verify_failed(int status)
{
    TEST_ASSERT(ble_br_obex_test_disconnected_cnt == 1);
    TEST_ASSERT(ble_br_obex_test_disconnected_status == status);
    ble_br_test_util_l2cap_verify_tx_disconnect(&ble_br_obex_test_ertm.chan);
    ble_br_test_util_verify_tx_none();
}

TEST_CASE_SELF(ble_br_obex_test_l2cap_connect)
{
    /* The features of a phone book client. */
    static const uint8_t app_params[] = { 0x10, 0x04, 0x00, 0x00, 0x00, 0x03 };
    /* CONNECT with them after the target. */
    static const uint8_t connect_req[] = {
        0x80, 0x00, 0x23, 0x10, 0x00, 0x02, 0x00, 0x46, 0x00, 0x13, 0x79, 0x61,
        0x35, 0xf0, 0xf0, 0xc5, 0x11, 0xd8, 0x09, 0x66, 0x08, 0x00, 0x20, 0x0c,
        0x9a, 0x66, 0x4c, 0x00, 0x09, 0x10, 0x04, 0x00, 0x00, 0x00, 0x03,
    };
    static const uint8_t forbidden[] = { 0xc3, 0x00, 0x07, 0x10,
                                         0x00, 0x04, 0x00 };
    struct ble_br_test_util_ertm_cfg cfg = ble_br_obex_test_ertm_cfg;
    struct ble_br_test_util_chan chan;
    const uint8_t *cmd;
    uint8_t buf[8];
    uint8_t ident;
    int rc;

    /*** A session over L2CAP: each packet is an SDU. */
    ble_br_obex_test_util_init();
    ble_br_obex_set_app_params(&ble_br_obex_test_obex, app_params, sizeof app_params);
    ble_br_obex_test_util_l2cap_open();

    ble_br_obex_test_util_l2cap_verify_tx(connect_req, sizeof connect_req);
    ble_br_obex_test_util_l2cap_rx(ble_br_obex_test_connect_rsp,
                                   sizeof ble_br_obex_test_connect_rsp, NULL, 0);
    TEST_ASSERT(ble_br_obex_test_connected_cnt == 1);
    TEST_ASSERT(ble_br_obex_test_connected_status == 0);
    TEST_ASSERT(ble_br_obex_test_obex.transport == BLE_BR_OBEX_TRANSPORT_L2CAP);
    TEST_ASSERT(ble_br_obex_test_obex.connect_code == BLE_BR_OBEX_RSP_SUCCESS);

    /* A session is open only once. */
    rc = ble_br_obex_connect_l2cap(&ble_br_obex_test_obex, 2,
                                   BLE_BR_OBEX_TEST_PSM, ble_br_obex_test_target,
                                   sizeof ble_br_obex_test_target);
    TEST_ASSERT(rc == BLE_HS_EALREADY);

    /* The session ends in order, then the channel is closed. */
    rc = ble_br_obex_disconnect(&ble_br_obex_test_obex);
    TEST_ASSERT(rc == 0);
    ble_br_obex_test_util_l2cap_verify_tx(ble_br_obex_test_disconnect_req,
                                          sizeof ble_br_obex_test_disconnect_req);

    ble_br_test_util_ertm_rx_sdu(&ble_br_obex_test_ertm, ble_br_obex_test_rsp_success,
                                 sizeof ble_br_obex_test_rsp_success);
    ble_br_obex_test_util_l2cap_verify_failed(BLE_HS_EDONE);
    ble_hs_test_util_assert_mbufs_freed(NULL);

    /*** The server refuses the session: the channel is closed. */
    ble_br_obex_test_util_init();
    ble_br_obex_test_util_l2cap_open();
    ble_br_obex_test_util_l2cap_verify_tx(ble_br_obex_test_connect_req,
                                          sizeof ble_br_obex_test_connect_req);

    ble_br_test_util_ertm_rx_sdu(&ble_br_obex_test_ertm, forbidden, sizeof forbidden);
    ble_br_test_util_l2cap_verify_tx_disconnect(&ble_br_obex_test_ertm.chan);
    TEST_ASSERT(ble_br_obex_test_connected_cnt == 1);
    TEST_ASSERT(ble_br_obex_test_connected_status == BLE_HS_EAUTHOR);
    TEST_ASSERT(ble_br_obex_test_obex.connect_code == BLE_BR_OBEX_RSP_FORBIDDEN);
    TEST_ASSERT(!ble_br_obex_test_obex.open_failed);

    /*** The peer refuses the channel. */
    rc = ble_br_obex_connect_l2cap(&ble_br_obex_test_obex, 2,
                                   BLE_BR_OBEX_TEST_PSM, ble_br_obex_test_target,
                                   sizeof ble_br_obex_test_target);
    TEST_ASSERT_FATAL(rc == 0);
    cmd = ble_br_test_util_verify_tx_sig(2, BLE_BR_TEST_UTIL_SIG_CONN_REQ, &ident, 4);
    TEST_ASSERT(get_le16(cmd + 0) == BLE_BR_OBEX_TEST_PSM);

    put_le16(buf + 0, 0);
    put_le16(buf + 2, get_le16(cmd + 2));
    put_le16(buf + 4, 0x0002);
    put_le16(buf + 6, 0);
    ble_br_test_util_rx_sig(2, BLE_BR_TEST_UTIL_SIG_CONN_RSP, ident, buf, 8);
    TEST_ASSERT(ble_br_obex_test_connected_cnt == 2);
    TEST_ASSERT(ble_br_obex_test_connected_status == BLE_HS_EREJECT);
    TEST_ASSERT(ble_br_obex_test_obex.connect_code == 0);
    TEST_ASSERT(ble_br_obex_test_obex.open_failed);

    /*** The peer has basic mode only, which is not enough. */
    ble_br_obex_test_util_init();
    rc = ble_br_obex_connect_l2cap(&ble_br_obex_test_obex, 2,
                                   BLE_BR_OBEX_TEST_PSM, ble_br_obex_test_target,
                                   sizeof ble_br_obex_test_target);
    TEST_ASSERT_FATAL(rc == 0);
    ble_br_test_util_l2cap_rx_conn_rsp(&chan, 2, BLE_BR_OBEX_TEST_PSM, 0x0060);
    ble_br_test_util_l2cap_rx_info_rsp(2, 0x00000080);

    ble_br_test_util_l2cap_verify_tx_disconnect(&chan);
    TEST_ASSERT(ble_br_obex_test_connected_cnt == 1);
    TEST_ASSERT(ble_br_obex_test_connected_status == BLE_HS_ENOTSUP);
    TEST_ASSERT(ble_br_obex_test_obex.connect_code == 0);
    TEST_ASSERT(ble_br_obex_test_obex.open_failed);

    /*** The peer takes SDUs that are smaller than the smallest packet: the
     *   channel is of no use, and no session is asked for on it.
     */
    ble_br_obex_test_util_init();
    rc = ble_br_obex_connect_l2cap(&ble_br_obex_test_obex, 2,
                                   BLE_BR_OBEX_TEST_PSM, ble_br_obex_test_target,
                                   sizeof ble_br_obex_test_target);
    TEST_ASSERT_FATAL(rc == 0);
    ble_br_test_util_l2cap_rx_conn_rsp(&chan, 2, BLE_BR_OBEX_TEST_PSM, 0x0060);
    cfg.mtu = 254;
    ble_br_test_util_ertm_config(&ble_br_obex_test_ertm, &chan, &cfg, 0);

    ble_br_test_util_l2cap_verify_tx_disconnect(&chan);
    ble_br_test_util_verify_tx_none();
    TEST_ASSERT(ble_br_obex_test_connected_cnt == 1);
    TEST_ASSERT(ble_br_obex_test_connected_status == BLE_HS_EMSGSIZE);
    TEST_ASSERT(ble_br_obex_test_obex.connect_code == 0);
    TEST_ASSERT(ble_br_obex_test_obex.open_failed);

    /* The smallest packet is enough. */
    ble_br_obex_test_util_init();
    rc = ble_br_obex_connect_l2cap(&ble_br_obex_test_obex, 2,
                                   BLE_BR_OBEX_TEST_PSM, ble_br_obex_test_target,
                                   sizeof ble_br_obex_test_target);
    TEST_ASSERT_FATAL(rc == 0);
    ble_br_test_util_l2cap_rx_conn_rsp(&chan, 2, BLE_BR_OBEX_TEST_PSM, 0x0060);
    cfg.mtu = 255;
    ble_br_test_util_ertm_config(&ble_br_obex_test_ertm, &chan, &cfg, 0);
    ble_br_obex_test_util_l2cap_verify_tx(ble_br_obex_test_connect_req,
                                          sizeof ble_br_obex_test_connect_req);
    ble_br_obex_test_util_l2cap_rx(ble_br_obex_test_connect_rsp,
                                   sizeof ble_br_obex_test_connect_rsp, NULL, 0);
    TEST_ASSERT(ble_br_obex_test_connected_cnt == 1);
    TEST_ASSERT(ble_br_obex_test_connected_status == 0);
    TEST_ASSERT(!ble_br_obex_test_obex.open_failed);

    /*** The peer closes the channel of a session. */
    ble_br_obex_test_util_l2cap_init_connected();
    ble_br_obex_test_util_l2cap_get_a();

    put_le16(buf + 0, ble_br_obex_test_ertm.chan.our_cid);
    put_le16(buf + 2, ble_br_obex_test_ertm.chan.peer_cid);
    ble_br_test_util_rx_sig(2, BLE_BR_TEST_UTIL_SIG_DISCONN_REQ,
                            ble_br_test_util_next_ident(), buf, 4);
    ble_br_test_util_verify_tx_sig(2, BLE_BR_TEST_UTIL_SIG_DISCONN_RSP, &ident, 4);
    TEST_ASSERT(ble_br_obex_test_disconnected_cnt == 1);
    TEST_ASSERT(ble_br_obex_test_disconnected_status == BLE_HS_ENOTCONN);
    TEST_ASSERT(ble_br_obex_test_rsp_cnt == 0);

    ble_br_test_util_verify_tx_none();
    ble_hs_test_util_assert_mbufs_freed(NULL);
}

TEST_CASE_SELF(ble_br_obex_test_srm)
{
    ble_br_obex_test_util_l2cap_init_connected();

    /*** An object that comes in three responses to one request. */
    ble_br_obex_test_util_l2cap_get_a();

    ble_br_obex_test_util_l2cap_rx(ble_br_obex_test_l2cap_rsp_srm,
                                   sizeof ble_br_obex_test_l2cap_rsp_srm, NULL, 0);
    ble_br_obex_test_util_verify_rsp(1, BLE_BR_OBEX_RSP_CONTINUE,
                                     ble_br_obex_test_l2cap_rsp_srm + 3,
                                     sizeof ble_br_obex_test_l2cap_rsp_srm - 3);

    ble_br_obex_test_util_l2cap_rx(ble_br_obex_test_l2cap_rsp_more,
                                   sizeof ble_br_obex_test_l2cap_rsp_more, NULL, 0);
    ble_br_obex_test_util_verify_rsp(2, BLE_BR_OBEX_RSP_CONTINUE,
                                     ble_br_obex_test_l2cap_rsp_more + 3,
                                     sizeof ble_br_obex_test_l2cap_rsp_more - 3);

    ble_br_obex_test_util_l2cap_rx(ble_br_obex_test_l2cap_rsp_end,
                                   sizeof ble_br_obex_test_l2cap_rsp_end, NULL, 0);
    ble_br_obex_test_util_verify_rsp(3, BLE_BR_OBEX_RSP_SUCCESS,
                                     ble_br_obex_test_l2cap_rsp_end + 3,
                                     sizeof ble_br_obex_test_l2cap_rsp_end - 3);

    /* Nothing is awaited anymore. */
    TEST_ASSERT(ble_br_obex_test_util_time_advance(BLE_BR_OBEX_TEST_RSP_TIMEOUT_MS) ==
                BLE_HS_FOREVER);

    /*** The mode is asked for again for the next object, which comes in
     *   one response.
     */
    ble_br_obex_test_util_l2cap_get_a();
    ble_br_obex_test_util_l2cap_rx(ble_br_obex_test_l2cap_rsp_end,
                                   sizeof ble_br_obex_test_l2cap_rsp_end, NULL, 0);
    ble_br_obex_test_util_verify_rsp(4, BLE_BR_OBEX_RSP_SUCCESS,
                                     ble_br_obex_test_l2cap_rsp_end + 3,
                                     sizeof ble_br_obex_test_l2cap_rsp_end - 3);

    TEST_ASSERT(ble_br_obex_test_disconnected_cnt == 0);

    /*** A response that nothing asked for: the server is out of step, and
     *   the session ends.
     */
    ble_br_test_util_ertm_rx_sdu(&ble_br_obex_test_ertm, ble_br_obex_test_l2cap_rsp_more,
                                 sizeof ble_br_obex_test_l2cap_rsp_more);
    TEST_ASSERT(ble_br_obex_test_rsp_cnt == 4);
    ble_br_obex_test_util_l2cap_verify_failed(BLE_HS_EBADDATA);

    ble_hs_test_util_assert_mbufs_freed(NULL);
}

TEST_CASE_SELF(ble_br_obex_test_srm_fallback)
{
    ble_br_obex_test_util_l2cap_init_connected();

    /*** The server does not enable the mode: each response is asked for. */
    ble_br_obex_test_util_l2cap_get_a();

    ble_br_obex_test_util_l2cap_rx(
        ble_br_obex_test_l2cap_rsp_more, sizeof ble_br_obex_test_l2cap_rsp_more,
        ble_br_obex_test_get_next_req, sizeof ble_br_obex_test_get_next_req);
    ble_br_obex_test_util_verify_rsp(1, BLE_BR_OBEX_RSP_CONTINUE,
                                     ble_br_obex_test_l2cap_rsp_more + 3,
                                     sizeof ble_br_obex_test_l2cap_rsp_more - 3);

    /* It is too late to enable it in a later response. */
    ble_br_obex_test_util_l2cap_rx(
        ble_br_obex_test_l2cap_rsp_srm, sizeof ble_br_obex_test_l2cap_rsp_srm,
        ble_br_obex_test_get_next_req, sizeof ble_br_obex_test_get_next_req);
    TEST_ASSERT(ble_br_obex_test_rsp_cnt == 2);

    ble_br_obex_test_util_l2cap_rx(
        ble_br_obex_test_l2cap_rsp_more, sizeof ble_br_obex_test_l2cap_rsp_more,
        ble_br_obex_test_get_next_req, sizeof ble_br_obex_test_get_next_req);
    TEST_ASSERT(ble_br_obex_test_rsp_cnt == 3);

    ble_br_obex_test_util_l2cap_rx(ble_br_obex_test_l2cap_rsp_end,
                                   sizeof ble_br_obex_test_l2cap_rsp_end, NULL, 0);
    ble_br_obex_test_util_verify_rsp(4, BLE_BR_OBEX_RSP_SUCCESS,
                                     ble_br_obex_test_l2cap_rsp_end + 3,
                                     sizeof ble_br_obex_test_l2cap_rsp_end - 3);

    /*** A change of folder does not ask for the mode. */
    {
        static const uint8_t setpath_req[] = {
            0x85, 0x00, 0x0d, 0x02, 0x00, 0xcb, 0x00,
            0x00, 0x00, 0x01, 0x01, 0x00, 0x03,
        };
        struct ble_br_obex_buf buf;
        int rc;

        rc = ble_br_obex_req_begin(&ble_br_obex_test_obex, BLE_BR_OBEX_OP_SETPATH,
                                   BLE_BR_OBEX_SETPATH_F_NO_CREATE, &buf);
        TEST_ASSERT_FATAL(rc == 0);
        rc = ble_br_obex_put_unicode(&buf, BLE_BR_OBEX_HDR_NAME, NULL, 0);
        TEST_ASSERT_FATAL(rc == 0);
        rc = ble_br_obex_req_send(&ble_br_obex_test_obex, &buf);
        TEST_ASSERT_FATAL(rc == 0);
        ble_br_obex_test_util_l2cap_verify_tx(setpath_req, sizeof setpath_req);
    }

    ble_br_obex_test_util_l2cap_rx(ble_br_obex_test_rsp_success,
                                   sizeof ble_br_obex_test_rsp_success, NULL, 0);
    ble_br_obex_test_util_verify_rsp(5, BLE_BR_OBEX_RSP_SUCCESS, NULL, 0);

    TEST_ASSERT(ble_br_obex_test_disconnected_cnt == 0);
    ble_hs_test_util_assert_mbufs_freed(NULL);
}

TEST_CASE_SELF(ble_br_obex_test_srmp)
{
    /* Continue: the mode is enabled, and the server asks to wait. */
    static const uint8_t rsp_srm_wait[] = {
        0x90, 0x00, 0x0c, 0x97, 0x01, 0x98, 0x01, 0x48, 0x00, 0x05, 'a', 'b',
    };
    static const uint8_t rsp_wait[] = {
        0x90, 0x00, 0x0a, 0x98, 0x01, 0x48, 0x00, 0x05, 'c', 'd',
    };
    /* Parameters that do not ask to wait: for the next response, and for
     * the next one after a wait, which is for requests only.
     */
    static const uint8_t rsp_other[] = {
        0x90, 0x00, 0x0a, 0x98, 0x00, 0x48, 0x00, 0x05, 'c', 'd',
    };
    static const uint8_t rsp_srm_other[] = {
        0x90, 0x00, 0x0c, 0x97, 0x01, 0x98, 0x02, 0x48, 0x00, 0x05, 'a', 'b',
    };

    ble_br_obex_test_util_l2cap_init_connected();

    /*** The server asks to wait for a request before it sends more, for as
     *   long as its responses tell so.
     */
    ble_br_obex_test_util_l2cap_get_a();

    ble_br_obex_test_util_l2cap_rx(rsp_srm_wait, sizeof rsp_srm_wait,
                                   ble_br_obex_test_get_next_req,
                                   sizeof ble_br_obex_test_get_next_req);
    ble_br_obex_test_util_verify_rsp(1, BLE_BR_OBEX_RSP_CONTINUE,
                                     rsp_srm_wait + 3, sizeof rsp_srm_wait - 3);

    ble_br_obex_test_util_l2cap_rx(rsp_wait, sizeof rsp_wait,
                                   ble_br_obex_test_get_next_req,
                                   sizeof ble_br_obex_test_get_next_req);
    TEST_ASSERT(ble_br_obex_test_rsp_cnt == 2);

    /* Then it sends on its own. */
    ble_br_obex_test_util_l2cap_rx(ble_br_obex_test_l2cap_rsp_more,
                                   sizeof ble_br_obex_test_l2cap_rsp_more, NULL, 0);
    TEST_ASSERT(ble_br_obex_test_rsp_cnt == 3);

    ble_br_obex_test_util_l2cap_rx(rsp_other, sizeof rsp_other, NULL, 0);
    TEST_ASSERT(ble_br_obex_test_rsp_cnt == 4);

    /* It cannot ask to wait again. */
    ble_br_obex_test_util_l2cap_rx(rsp_wait, sizeof rsp_wait, NULL, 0);
    TEST_ASSERT(ble_br_obex_test_rsp_cnt == 5);

    ble_br_obex_test_util_l2cap_rx(ble_br_obex_test_l2cap_rsp_end,
                                   sizeof ble_br_obex_test_l2cap_rsp_end, NULL, 0);
    ble_br_obex_test_util_verify_rsp(6, BLE_BR_OBEX_RSP_SUCCESS,
                                     ble_br_obex_test_l2cap_rsp_end + 3,
                                     sizeof ble_br_obex_test_l2cap_rsp_end - 3);

    /*** A request to wait means nothing without the mode. */
    ble_br_obex_test_util_l2cap_get_a();
    ble_br_obex_test_util_l2cap_rx(rsp_wait, sizeof rsp_wait,
                                   ble_br_obex_test_get_next_req,
                                   sizeof ble_br_obex_test_get_next_req);
    ble_br_obex_test_util_l2cap_rx(
        ble_br_obex_test_l2cap_rsp_more, sizeof ble_br_obex_test_l2cap_rsp_more,
        ble_br_obex_test_get_next_req, sizeof ble_br_obex_test_get_next_req);
    ble_br_obex_test_util_l2cap_rx(ble_br_obex_test_l2cap_rsp_end,
                                   sizeof ble_br_obex_test_l2cap_rsp_end, NULL, 0);
    TEST_ASSERT(ble_br_obex_test_rsp_cnt == 9);

    /*** Only a request to wait makes the host send a request. */
    ble_br_obex_test_util_l2cap_get_a();
    ble_br_obex_test_util_l2cap_rx(rsp_srm_other, sizeof rsp_srm_other, NULL, 0);
    ble_br_obex_test_util_l2cap_rx(rsp_wait, sizeof rsp_wait, NULL, 0);
    ble_br_obex_test_util_l2cap_rx(ble_br_obex_test_l2cap_rsp_end,
                                   sizeof ble_br_obex_test_l2cap_rsp_end, NULL, 0);
    TEST_ASSERT(ble_br_obex_test_rsp_cnt == 12);

    TEST_ASSERT(ble_br_obex_test_disconnected_cnt == 0);
    ble_hs_test_util_assert_mbufs_freed(NULL);
}

TEST_CASE_SELF(ble_br_obex_test_srm_abort)
{
    static const uint8_t rsp_srm_wait[] = {
        0x90, 0x00, 0x0c, 0x97, 0x01, 0x98, 0x01, 0x48, 0x00, 0x05, 'a', 'b',
    };
    static const uint8_t bad_request[] = { 0xc0, 0x00, 0x03 };
    struct ble_br_obex_buf buf;
    int rc;

    ble_br_obex_test_util_l2cap_init_connected();

    /*** The server sends on its own: it is told to stop at once. */
    ble_br_obex_test_util_l2cap_get_a();
    ble_br_obex_test_util_l2cap_rx(ble_br_obex_test_l2cap_rsp_srm,
                                   sizeof ble_br_obex_test_l2cap_rsp_srm, NULL, 0);
    TEST_ASSERT(ble_br_obex_test_rsp_cnt == 1);

    rc = ble_br_obex_abort(&ble_br_obex_test_obex);
    TEST_ASSERT(rc == 0);
    ble_br_obex_test_util_l2cap_verify_tx(ble_br_obex_test_abort_req,
                                          sizeof ble_br_obex_test_abort_req);

    /* Nothing else can be done meanwhile. */
    rc = ble_br_obex_abort(&ble_br_obex_test_obex);
    TEST_ASSERT(rc == BLE_HS_EINVAL);
    rc = ble_br_obex_disconnect(&ble_br_obex_test_obex);
    TEST_ASSERT(rc == BLE_HS_EBUSY);

    /* What it sent before it got told is dropped. */
    ble_br_obex_test_util_l2cap_rx(ble_br_obex_test_l2cap_rsp_more,
                                   sizeof ble_br_obex_test_l2cap_rsp_more, NULL, 0);
    ble_br_obex_test_util_l2cap_rx(ble_br_obex_test_l2cap_rsp_more,
                                   sizeof ble_br_obex_test_l2cap_rsp_more, NULL, 0);
    TEST_ASSERT(ble_br_obex_test_rsp_cnt == 1);

    /* A response with no end of the object may be the one to the ABORT, or
     * the last one of an object that has no end: no request goes out until
     * nothing else came for a while.
     */
    ble_br_obex_test_util_l2cap_rx(ble_br_obex_test_rsp_success,
                                   sizeof ble_br_obex_test_rsp_success, NULL, 0);
    TEST_ASSERT(ble_br_obex_test_rsp_cnt == 1);
    rc = ble_br_obex_req_begin(&ble_br_obex_test_obex, BLE_BR_OBEX_OP_GET, 0, &buf);
    TEST_ASSERT(rc == BLE_HS_EBUSY);
    rc = ble_br_obex_disconnect(&ble_br_obex_test_obex);
    TEST_ASSERT(rc == BLE_HS_EBUSY);

    TEST_ASSERT(
        ble_br_obex_test_util_time_advance(BLE_BR_OBEX_TEST_SETTLE_TIMEOUT_MS / 2) ==
        (int32_t)ble_npl_time_ms_to_ticks32(BLE_BR_OBEX_TEST_SETTLE_TIMEOUT_MS / 2));
    TEST_ASSERT(ble_br_obex_test_rsp_cnt == 1);
    TEST_ASSERT(ble_br_obex_test_util_time_advance(
                    BLE_BR_OBEX_TEST_SETTLE_TIMEOUT_MS / 2) == BLE_HS_FOREVER);
    ble_br_obex_test_util_verify_rsp(2, BLE_BR_OBEX_RSP_SUCCESS, NULL, 0);
    TEST_ASSERT(ble_br_obex_test_disconnected_cnt == 0);

    /*** The object ends before the server gets told: its end is not the
     *   response to the ABORT.
     */
    ble_br_obex_test_util_l2cap_get_a();
    ble_br_obex_test_util_l2cap_rx(ble_br_obex_test_l2cap_rsp_srm,
                                   sizeof ble_br_obex_test_l2cap_rsp_srm, NULL, 0);
    TEST_ASSERT(ble_br_obex_test_rsp_cnt == 3);

    rc = ble_br_obex_abort(&ble_br_obex_test_obex);
    TEST_ASSERT(rc == 0);
    ble_br_obex_test_util_l2cap_verify_tx(ble_br_obex_test_abort_req,
                                          sizeof ble_br_obex_test_abort_req);

    ble_br_obex_test_util_l2cap_rx(ble_br_obex_test_l2cap_rsp_end,
                                   sizeof ble_br_obex_test_l2cap_rsp_end, NULL, 0);
    TEST_ASSERT(ble_br_obex_test_rsp_cnt == 3);

    ble_br_obex_test_util_l2cap_rx(ble_br_obex_test_rsp_success,
                                   sizeof ble_br_obex_test_rsp_success, NULL, 0);
    ble_br_obex_test_util_verify_rsp(4, BLE_BR_OBEX_RSP_SUCCESS, NULL, 0);

    /*** The server waits for a request: it gets the ABORT in its place. */
    ble_br_obex_test_util_l2cap_get_a();
    rc = ble_br_obex_abort(&ble_br_obex_test_obex);
    TEST_ASSERT(rc == 0);
    ble_br_test_util_verify_tx_none();

    ble_br_obex_test_util_l2cap_rx(
        ble_br_obex_test_l2cap_rsp_srm, sizeof ble_br_obex_test_l2cap_rsp_srm,
        ble_br_obex_test_abort_req, sizeof ble_br_obex_test_abort_req);
    TEST_ASSERT(ble_br_obex_test_rsp_cnt == 4);

    /* It enabled the mode: more of the object may be on its way. */
    ble_br_obex_test_util_l2cap_rx(ble_br_obex_test_l2cap_rsp_more,
                                   sizeof ble_br_obex_test_l2cap_rsp_more, NULL, 0);
    TEST_ASSERT(ble_br_obex_test_rsp_cnt == 4);
    TEST_ASSERT(ble_br_obex_test_disconnected_cnt == 0);

    /* The object ends with no end, then the server answers the ABORT: the
     * next request can go out at once, and its response is its own.
     */
    ble_br_obex_test_util_l2cap_rx(ble_br_obex_test_rsp_success,
                                   sizeof ble_br_obex_test_rsp_success, NULL, 0);
    TEST_ASSERT(ble_br_obex_test_rsp_cnt == 4);
    rc = ble_br_obex_req_begin(&ble_br_obex_test_obex, BLE_BR_OBEX_OP_GET, 0, &buf);
    TEST_ASSERT(rc == BLE_HS_EBUSY);

    ble_br_obex_test_util_l2cap_rx(ble_br_obex_test_rsp_success,
                                   sizeof ble_br_obex_test_rsp_success, NULL, 0);
    ble_br_obex_test_util_verify_rsp(5, BLE_BR_OBEX_RSP_SUCCESS, NULL, 0);
    TEST_ASSERT(ble_br_obex_test_util_time_advance(BLE_BR_OBEX_TEST_RSP_TIMEOUT_MS) ==
                BLE_HS_FOREVER);
    TEST_ASSERT(ble_br_obex_test_rsp_cnt == 5);

    ble_br_obex_test_util_l2cap_get_a();
    ble_br_obex_test_util_l2cap_rx(rsp_srm_wait, sizeof rsp_srm_wait,
                                   ble_br_obex_test_get_next_req,
                                   sizeof ble_br_obex_test_get_next_req);
    TEST_ASSERT(ble_br_obex_test_rsp_cnt == 6);

    rc = ble_br_obex_abort(&ble_br_obex_test_obex);
    TEST_ASSERT(rc == 0);
    ble_br_test_util_verify_tx_none();

    ble_br_obex_test_util_l2cap_rx(
        ble_br_obex_test_l2cap_rsp_more, sizeof ble_br_obex_test_l2cap_rsp_more,
        ble_br_obex_test_abort_req, sizeof ble_br_obex_test_abort_req);
    TEST_ASSERT(ble_br_obex_test_rsp_cnt == 6);

    /* It did not ask to wait anymore: more may be on its way too. */
    ble_br_obex_test_util_l2cap_rx(ble_br_obex_test_rsp_success,
                                   sizeof ble_br_obex_test_rsp_success, NULL, 0);
    TEST_ASSERT(ble_br_obex_test_rsp_cnt == 6);
    ble_br_obex_test_util_time_advance(BLE_BR_OBEX_TEST_SETTLE_TIMEOUT_MS);
    ble_br_obex_test_util_verify_rsp(7, BLE_BR_OBEX_RSP_SUCCESS, NULL, 0);
    TEST_ASSERT(ble_br_obex_test_disconnected_cnt == 0);

    /*** The server refuses to stop: the session is of no use anymore. */
    ble_br_obex_test_util_l2cap_get_a();
    ble_br_obex_test_util_l2cap_rx(ble_br_obex_test_l2cap_rsp_srm,
                                   sizeof ble_br_obex_test_l2cap_rsp_srm, NULL, 0);

    rc = ble_br_obex_abort(&ble_br_obex_test_obex);
    TEST_ASSERT(rc == 0);
    ble_br_obex_test_util_l2cap_verify_tx(ble_br_obex_test_abort_req,
                                          sizeof ble_br_obex_test_abort_req);

    ble_br_test_util_ertm_rx_sdu(&ble_br_obex_test_ertm, bad_request,
                                 sizeof bad_request);
    ble_br_obex_test_util_l2cap_verify_failed(BLE_HS_EINVAL);

    /*** The response to the ABORT comes after the time the server is given
     *   for it: nothing asked for it anymore, and the session ends before
     *   it is taken for another one.
     */
    ble_br_obex_test_util_l2cap_init_connected();
    ble_br_obex_test_util_l2cap_get_a();
    ble_br_obex_test_util_l2cap_rx(ble_br_obex_test_l2cap_rsp_srm,
                                   sizeof ble_br_obex_test_l2cap_rsp_srm, NULL, 0);
    rc = ble_br_obex_abort(&ble_br_obex_test_obex);
    TEST_ASSERT(rc == 0);
    ble_br_obex_test_util_l2cap_verify_tx(ble_br_obex_test_abort_req,
                                          sizeof ble_br_obex_test_abort_req);

    ble_br_obex_test_util_l2cap_rx(ble_br_obex_test_rsp_success,
                                   sizeof ble_br_obex_test_rsp_success, NULL, 0);
    ble_br_obex_test_util_time_advance(BLE_BR_OBEX_TEST_SETTLE_TIMEOUT_MS);
    ble_br_obex_test_util_verify_rsp(2, BLE_BR_OBEX_RSP_SUCCESS, NULL, 0);

    ble_br_test_util_ertm_rx_sdu(&ble_br_obex_test_ertm, ble_br_obex_test_rsp_success,
                                 sizeof ble_br_obex_test_rsp_success);
    TEST_ASSERT(ble_br_obex_test_rsp_cnt == 2);
    ble_br_obex_test_util_l2cap_verify_failed(BLE_HS_EBADDATA);

    /*** What follows a response that may be the one to the ABORT is not
     *   success: the session is of no use anymore.
     */
    ble_br_obex_test_util_l2cap_init_connected();
    ble_br_obex_test_util_l2cap_get_a();
    ble_br_obex_test_util_l2cap_rx(ble_br_obex_test_l2cap_rsp_srm,
                                   sizeof ble_br_obex_test_l2cap_rsp_srm, NULL, 0);
    rc = ble_br_obex_abort(&ble_br_obex_test_obex);
    TEST_ASSERT(rc == 0);
    ble_br_obex_test_util_l2cap_verify_tx(ble_br_obex_test_abort_req,
                                          sizeof ble_br_obex_test_abort_req);

    ble_br_obex_test_util_l2cap_rx(ble_br_obex_test_rsp_success,
                                   sizeof ble_br_obex_test_rsp_success, NULL, 0);
    ble_br_test_util_ertm_rx_sdu(&ble_br_obex_test_ertm, ble_br_obex_test_l2cap_rsp_more,
                                 sizeof ble_br_obex_test_l2cap_rsp_more);
    TEST_ASSERT(ble_br_obex_test_rsp_cnt == 1);
    ble_br_obex_test_util_l2cap_verify_failed(BLE_HS_EREJECT);

    ble_hs_test_util_assert_mbufs_freed(NULL);
}

TEST_CASE_SELF(ble_br_obex_test_l2cap_flow_control)
{
    /* GET for an object of type "a" that asks for the single response mode,
     * and for the server to wait for each request; GET for the next part
     * that asks it to keep waiting.
     */
    static const uint8_t get_req[] = {
        0x83, 0x00, 0x11, 0xcb, 0x00, 0x00, 0x00, 0x01, 0x97,
        0x01, 0x98, 0x01, 0x42, 0x00, 0x05, 'a',  0x00,
    };
    static const uint8_t get_next_req[] = {
        0x83, 0x00, 0x0a, 0xcb, 0x00, 0x00, 0x00, 0x01, 0x98, 0x01,
    };
    struct ble_br_obex_buf buf;
    struct os_mbuf *oms;
    int rc;

    ble_br_obex_test_util_l2cap_init_connected();
    ble_br_obex_set_flow_control(&ble_br_obex_test_obex, true);

    /*** The server enables the mode, and waits for a request after each
     *   response: the one the owner asks for.
     */
    ble_br_obex_test_util_get("a", 2);
    ble_br_obex_test_util_l2cap_verify_tx(get_req, sizeof get_req);

    ble_br_obex_test_util_l2cap_rx(ble_br_obex_test_l2cap_rsp_srm,
                                   sizeof ble_br_obex_test_l2cap_rsp_srm, NULL, 0);
    TEST_ASSERT(ble_br_obex_test_rsp_cnt == 1);
    TEST_ASSERT(ble_br_obex_test_util_time_advance(
                    2 * BLE_BR_OBEX_TEST_RSP_TIMEOUT_MS) == BLE_HS_FOREVER);

    rc = ble_br_obex_next(&ble_br_obex_test_obex);
    TEST_ASSERT(rc == 0);
    ble_br_obex_test_util_l2cap_verify_tx(get_next_req, sizeof get_next_req);

    ble_br_obex_test_util_l2cap_rx(ble_br_obex_test_l2cap_rsp_more,
                                   sizeof ble_br_obex_test_l2cap_rsp_more, NULL, 0);
    TEST_ASSERT(ble_br_obex_test_rsp_cnt == 2);
    rc = ble_br_obex_next(&ble_br_obex_test_obex);
    TEST_ASSERT(rc == 0);
    ble_br_obex_test_util_l2cap_verify_tx(get_next_req, sizeof get_next_req);

    ble_br_obex_test_util_l2cap_rx(ble_br_obex_test_l2cap_rsp_end,
                                   sizeof ble_br_obex_test_l2cap_rsp_end, NULL, 0);
    ble_br_obex_test_util_verify_rsp(3, BLE_BR_OBEX_RSP_SUCCESS,
                                     ble_br_obex_test_l2cap_rsp_end + 3,
                                     sizeof ble_br_obex_test_l2cap_rsp_end - 3);

    /*** The owner stops the object it holds: the server waits, so that it
     *   is told at once and nothing of the object is on its way.
     */
    ble_br_obex_test_util_get("a", 2);
    ble_br_obex_test_util_l2cap_verify_tx(get_req, sizeof get_req);
    ble_br_obex_test_util_l2cap_rx(ble_br_obex_test_l2cap_rsp_srm,
                                   sizeof ble_br_obex_test_l2cap_rsp_srm, NULL, 0);
    TEST_ASSERT(ble_br_obex_test_rsp_cnt == 4);

    rc = ble_br_obex_abort(&ble_br_obex_test_obex);
    TEST_ASSERT(rc == 0);
    ble_br_obex_test_util_l2cap_verify_tx(ble_br_obex_test_abort_req,
                                          sizeof ble_br_obex_test_abort_req);
    ble_br_obex_test_util_l2cap_rx(ble_br_obex_test_rsp_success,
                                   sizeof ble_br_obex_test_rsp_success, NULL, 0);
    ble_br_obex_test_util_verify_rsp(5, BLE_BR_OBEX_RSP_SUCCESS, NULL, 0);

    /*** The server does not enable the mode: it is not asked to wait. */
    ble_br_obex_test_util_get("a", 2);
    ble_br_obex_test_util_l2cap_verify_tx(get_req, sizeof get_req);
    ble_br_obex_test_util_l2cap_rx(ble_br_obex_test_l2cap_rsp_more,
                                   sizeof ble_br_obex_test_l2cap_rsp_more, NULL, 0);
    TEST_ASSERT(ble_br_obex_test_rsp_cnt == 6);

    rc = ble_br_obex_next(&ble_br_obex_test_obex);
    TEST_ASSERT(rc == 0);
    ble_br_obex_test_util_l2cap_verify_tx(ble_br_obex_test_get_next_req,
                                          sizeof ble_br_obex_test_get_next_req);
    ble_br_obex_test_util_l2cap_rx(ble_br_obex_test_l2cap_rsp_end,
                                   sizeof ble_br_obex_test_l2cap_rsp_end, NULL, 0);
    TEST_ASSERT(ble_br_obex_test_rsp_cnt == 7);
    TEST_ASSERT(ble_br_obex_test_disconnected_cnt == 0);

    /*** The server does not wait: the session ends. */
    ble_br_obex_test_util_get("a", 2);
    ble_br_obex_test_util_l2cap_verify_tx(get_req, sizeof get_req);
    ble_br_obex_test_util_l2cap_rx(ble_br_obex_test_l2cap_rsp_srm,
                                   sizeof ble_br_obex_test_l2cap_rsp_srm, NULL, 0);

    ble_br_test_util_ertm_rx_sdu(&ble_br_obex_test_ertm, ble_br_obex_test_l2cap_rsp_more,
                                 sizeof ble_br_obex_test_l2cap_rsp_more);
    TEST_ASSERT(ble_br_obex_test_rsp_cnt == 8);
    ble_br_obex_test_util_l2cap_verify_failed(BLE_HS_EBADDATA);

    /*** There is no buffer for the request the owner asks for: the session
     *   ends, which the owner is told out of its call.
     */
    ble_br_obex_test_util_l2cap_init_connected();
    ble_br_obex_set_flow_control(&ble_br_obex_test_obex, true);
    ble_br_obex_test_util_get("a", 2);
    ble_br_obex_test_util_l2cap_verify_tx(get_req, sizeof get_req);
    ble_br_obex_test_util_l2cap_rx(ble_br_obex_test_l2cap_rsp_srm,
                                   sizeof ble_br_obex_test_l2cap_rsp_srm, NULL, 0);

    oms = ble_hs_test_util_mbuf_alloc_all_but(0);
    rc = ble_br_obex_next(&ble_br_obex_test_obex);
    TEST_ASSERT(rc == 0);
    TEST_ASSERT(ble_br_obex_test_disconnected_cnt == 0);
    rc = os_mbuf_free_chain(oms);
    TEST_ASSERT_FATAL(rc == 0);

    ble_br_obex_test_util_time_advance(0);
    ble_br_obex_test_util_l2cap_verify_failed(BLE_HS_ENOMEM);

    /* The same for the request to stop. */
    ble_br_obex_test_util_l2cap_init_connected();
    ble_br_obex_set_flow_control(&ble_br_obex_test_obex, true);
    ble_br_obex_test_util_get("a", 2);
    ble_br_obex_test_util_l2cap_verify_tx(get_req, sizeof get_req);
    ble_br_obex_test_util_l2cap_rx(ble_br_obex_test_l2cap_rsp_srm,
                                   sizeof ble_br_obex_test_l2cap_rsp_srm, NULL, 0);

    oms = ble_hs_test_util_mbuf_alloc_all_but(0);
    rc = ble_br_obex_abort(&ble_br_obex_test_obex);
    TEST_ASSERT(rc == 0);
    TEST_ASSERT(ble_br_obex_test_disconnected_cnt == 0);
    rc = os_mbuf_free_chain(oms);
    TEST_ASSERT_FATAL(rc == 0);

    ble_br_obex_test_util_time_advance(0);
    ble_br_obex_test_util_l2cap_verify_failed(BLE_HS_ENOMEM);

    /*** A request that does not go out at all is not in course. */
    ble_br_obex_test_util_l2cap_init_connected();

    oms = ble_hs_test_util_mbuf_alloc_all_but(0);
    rc = ble_br_obex_req_begin(&ble_br_obex_test_obex, BLE_BR_OBEX_OP_GET, 0, &buf);
    TEST_ASSERT_FATAL(rc == 0);
    rc = ble_br_obex_req_send(&ble_br_obex_test_obex, &buf);
    TEST_ASSERT(rc == BLE_HS_ENOMEM);
    rc = os_mbuf_free_chain(oms);
    TEST_ASSERT_FATAL(rc == 0);

    TEST_ASSERT(ble_br_obex_test_util_time_advance(BLE_BR_OBEX_TEST_RSP_TIMEOUT_MS) ==
                BLE_HS_FOREVER);
    ble_br_obex_test_util_l2cap_get_a();
    ble_br_obex_test_util_l2cap_rx(ble_br_obex_test_l2cap_rsp_end,
                                   sizeof ble_br_obex_test_l2cap_rsp_end, NULL, 0);
    TEST_ASSERT(ble_br_obex_test_rsp_cnt == 1);
    TEST_ASSERT(ble_br_obex_test_disconnected_cnt == 0);

    ble_hs_test_util_assert_mbufs_freed(NULL);
}

TEST_CASE_SELF(ble_br_obex_test_srm_timeout)
{
    int rc;

    /*** Each response gives the server its time again. */
    ble_br_obex_test_util_l2cap_init_connected();
    ble_br_obex_test_util_l2cap_get_a();

    ble_br_obex_test_util_time_advance(BLE_BR_OBEX_TEST_RSP_TIMEOUT_MS - 1000);
    ble_br_obex_test_util_l2cap_rx(ble_br_obex_test_l2cap_rsp_srm,
                                   sizeof ble_br_obex_test_l2cap_rsp_srm, NULL, 0);

    ble_br_obex_test_util_time_advance(BLE_BR_OBEX_TEST_RSP_TIMEOUT_MS - 1000);
    ble_br_obex_test_util_l2cap_rx(ble_br_obex_test_l2cap_rsp_more,
                                   sizeof ble_br_obex_test_l2cap_rsp_more, NULL, 0);

    ble_br_obex_test_util_time_advance(BLE_BR_OBEX_TEST_RSP_TIMEOUT_MS - 1000);
    TEST_ASSERT(ble_br_obex_test_disconnected_cnt == 0);
    ble_br_test_util_verify_tx_none();

    /* It stops sending: the session ends. */
    ble_br_obex_test_util_time_advance(1000);
    TEST_ASSERT(ble_br_obex_test_rsp_cnt == 2);
    ble_br_obex_test_util_l2cap_verify_failed(BLE_HS_ETIMEOUT);

    /*** So does what it sends after it got told to stop. */
    ble_br_obex_test_util_l2cap_init_connected();
    ble_br_obex_test_util_l2cap_get_a();
    ble_br_obex_test_util_l2cap_rx(ble_br_obex_test_l2cap_rsp_srm,
                                   sizeof ble_br_obex_test_l2cap_rsp_srm, NULL, 0);

    rc = ble_br_obex_abort(&ble_br_obex_test_obex);
    TEST_ASSERT(rc == 0);
    ble_br_obex_test_util_l2cap_verify_tx(ble_br_obex_test_abort_req,
                                          sizeof ble_br_obex_test_abort_req);

    ble_br_obex_test_util_time_advance(BLE_BR_OBEX_TEST_RSP_TIMEOUT_MS - 1000);
    ble_br_obex_test_util_l2cap_rx(ble_br_obex_test_l2cap_rsp_more,
                                   sizeof ble_br_obex_test_l2cap_rsp_more, NULL, 0);

    ble_br_obex_test_util_time_advance(BLE_BR_OBEX_TEST_RSP_TIMEOUT_MS - 1000);
    TEST_ASSERT(ble_br_obex_test_disconnected_cnt == 0);

    ble_br_obex_test_util_time_advance(1000);
    TEST_ASSERT(ble_br_obex_test_rsp_cnt == 1);
    ble_br_obex_test_util_l2cap_verify_failed(BLE_HS_ETIMEOUT);

    /*** The session is closed while the server sends. */
    ble_br_obex_test_util_l2cap_init_connected();
    ble_br_obex_test_util_l2cap_get_a();
    ble_br_obex_test_util_l2cap_rx(ble_br_obex_test_l2cap_rsp_srm,
                                   sizeof ble_br_obex_test_l2cap_rsp_srm, NULL, 0);

    ble_br_obex_close(&ble_br_obex_test_obex);
    ble_br_test_util_l2cap_verify_tx_disconnect(&ble_br_obex_test_ertm.chan);
    TEST_ASSERT(ble_br_obex_test_disconnected_cnt == 0);
    TEST_ASSERT(ble_br_obex_test_util_time_advance(BLE_BR_OBEX_TEST_RSP_TIMEOUT_MS) ==
                BLE_HS_FOREVER);

    ble_br_test_util_verify_tx_none();
    ble_hs_test_util_assert_mbufs_freed(NULL);
}

TEST_CASE_SELF(ble_br_obex_test_l2cap_malformed)
{
    /* A packet that is not as long as it tells. */
    static const uint8_t bad_len[] = { 0x90, 0x00, 0x09, 0x48,
                                       0x00, 0x05, 'a',  'b' };
    /* A packet with a byte after its last header. */
    static const uint8_t bad_tail[] = { 0x90, 0x00, 0x09, 0x48, 0x00,
                                        0x05, 'a',  'b',  0x00 };
    /* A header of the single response mode with no value. */
    static const uint8_t bad_srm[] = { 0x90, 0x00, 0x04, 0x97 };
    /* A body that goes past the end of the packet. */
    static const uint8_t bad_body[] = { 0x90, 0x00, 0x08, 0x48,
                                        0x00, 0x06, 'a',  'b' };
    uint8_t large[MYNEWT_VAL(BLE_BREDR_OBEX_MAX_PKT_LEN) + 1];

    /*** A packet is an SDU: nothing more, nothing less. */
    ble_br_obex_test_util_l2cap_init_connected();
    ble_br_obex_test_util_l2cap_get_a();
    ble_br_test_util_ertm_rx_sdu(&ble_br_obex_test_ertm, bad_len, sizeof bad_len);
    TEST_ASSERT(ble_br_obex_test_rsp_cnt == 0);
    ble_br_obex_test_util_l2cap_verify_failed(BLE_HS_EBADDATA);

    ble_br_obex_test_util_l2cap_init_connected();
    ble_br_obex_test_util_l2cap_get_a();
    ble_br_test_util_ertm_rx_sdu(&ble_br_obex_test_ertm, bad_tail, sizeof bad_tail);
    ble_br_obex_test_util_l2cap_verify_failed(BLE_HS_EBADDATA);

    /* One with no room for its length. */
    ble_br_obex_test_util_l2cap_init_connected();
    ble_br_obex_test_util_l2cap_get_a();
    ble_br_test_util_ertm_rx_sdu(&ble_br_obex_test_ertm, bad_len, 2);
    ble_br_obex_test_util_l2cap_verify_failed(BLE_HS_EBADDATA);

    /* One larger than the host takes. */
    ble_br_obex_test_util_l2cap_init_connected();
    ble_br_obex_test_util_l2cap_get_a();
    memset(large, 0, sizeof large);
    large[0] = 0x90;
    put_be16(large + 1, sizeof large);
    ble_br_test_util_ertm_rx_sdu(&ble_br_obex_test_ertm, large, sizeof large);
    ble_br_obex_test_util_l2cap_verify_failed(BLE_HS_EBADDATA);

    /*** Malformed headers. */
    ble_br_obex_test_util_l2cap_init_connected();
    ble_br_obex_test_util_l2cap_get_a();
    ble_br_test_util_ertm_rx_sdu(&ble_br_obex_test_ertm, bad_srm, sizeof bad_srm);
    TEST_ASSERT(ble_br_obex_test_rsp_cnt == 0);
    ble_br_obex_test_util_l2cap_verify_failed(BLE_HS_EBADDATA);

    /* In a response the server sends on its own. */
    ble_br_obex_test_util_l2cap_init_connected();
    ble_br_obex_test_util_l2cap_get_a();
    ble_br_obex_test_util_l2cap_rx(ble_br_obex_test_l2cap_rsp_srm,
                                   sizeof ble_br_obex_test_l2cap_rsp_srm, NULL, 0);
    ble_br_test_util_ertm_rx_sdu(&ble_br_obex_test_ertm, bad_body, sizeof bad_body);
    TEST_ASSERT(ble_br_obex_test_rsp_cnt == 1);
    ble_br_obex_test_util_l2cap_verify_failed(BLE_HS_EBADDATA);

    ble_hs_test_util_assert_mbufs_freed(NULL);
}

#endif

#endif

TEST_SUITE(ble_br_obex_test_suite)
{
#if MYNEWT_VAL(BLE_BREDR_PBAP_PCE)
    ble_br_obex_test_hdr_encode();
    ble_br_obex_test_hdr_decode();
    ble_br_obex_test_connect();
    ble_br_obex_test_connect_no_conn_id();
    ble_br_obex_test_connect_fail();
    ble_br_obex_test_segmentation();
    ble_br_obex_test_reassembly();
    ble_br_obex_test_malformed();
    ble_br_obex_test_get();
    ble_br_obex_test_rsp_status();
    ble_br_obex_test_abort();
    ble_br_obex_test_timeout();
    ble_br_obex_test_disconnect();
    ble_br_obex_test_srm_rfcomm();
    ble_br_obex_test_flow_control();
    ble_br_obex_test_empty_rsp();
#if MYNEWT_VAL(BLE_BREDR_L2CAP_ERTM)
    ble_br_obex_test_l2cap_connect();
    ble_br_obex_test_srm();
    ble_br_obex_test_srm_fallback();
    ble_br_obex_test_srmp();
    ble_br_obex_test_srm_abort();
    ble_br_obex_test_l2cap_flow_control();
    ble_br_obex_test_srm_timeout();
    ble_br_obex_test_l2cap_malformed();
#endif
#endif
}
