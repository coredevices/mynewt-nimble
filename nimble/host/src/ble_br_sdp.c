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
#include "ble_br_sdp_priv.h"

#define BLE_BR_SDP_PDU_ERROR_RSP       0x01
#define BLE_BR_SDP_PDU_SEARCH_REQ      0x02
#define BLE_BR_SDP_PDU_SEARCH_RSP      0x03
#define BLE_BR_SDP_PDU_ATTR_REQ        0x04
#define BLE_BR_SDP_PDU_ATTR_RSP        0x05
#define BLE_BR_SDP_PDU_SEARCH_ATTR_REQ 0x06
#define BLE_BR_SDP_PDU_SEARCH_ATTR_RSP 0x07

#define BLE_BR_SDP_ERR_INVALID_HANDLE 0x0002
#define BLE_BR_SDP_ERR_INVALID_SYNTAX 0x0003
#define BLE_BR_SDP_ERR_INVALID_SIZE   0x0004
#define BLE_BR_SDP_ERR_INVALID_CONT   0x0005
#define BLE_BR_SDP_ERR_NO_RESOURCES   0x0006

#define BLE_BR_SDP_HDR_SZ 5

/* The least attribute bytes a request can ask for */
#define BLE_BR_SDP_MAX_BYTES_MIN 7

/* Record handles the server gives out start here */
#define BLE_BR_SDP_HANDLE_BASE 0x00010000

/* The server continues a response from an offset, which it hands out */
#define BLE_BR_SDP_CONT_LEN     2
#define BLE_BR_SDP_CONT_MAX_LEN 16

#define BLE_BR_SDP_SERVER_BUF_SZ     192
#define BLE_BR_SDP_CLIENT_BUF_SZ     160
#define BLE_BR_SDP_CLIENT_TIMEOUT    30000
#define BLE_BR_SDP_CLIENT_MAX_ROUNDS 8

/* Attribute bytes the client asks for in a response: the same in all the
 * requests of a search, and what a channel of the smallest MTU takes
 */
#define BLE_BR_SDP_CLIENT_MAX_BYTES                                            \
    BLE_BR_MIN(BLE_BR_SDP_CLIENT_BUF_SZ,                                       \
               MYNEWT_VAL(BLE_BREDR_L2CAP_MTU) - BLE_BR_SDP_HDR_SZ - 2 - 1 -   \
                   BLE_BR_SDP_CONT_MAX_LEN)

/* The first PSM a service can have of its own */
#define BLE_BR_SDP_PSM_DYN_MIN 0x1001

/* An attribute ID, as a data element */
#define BLE_BR_SDP_ATTR_ID_SZ 3

/* Where the client is at in the attribute lists it gets */
#define BLE_BR_SDP_CLIENT_LISTS  0
#define BLE_BR_SDP_CLIENT_RECORD 1
#define BLE_BR_SDP_CLIENT_ATTR   2

struct ble_br_sdp_elem {
    uint8_t type;
    const uint8_t *data;
    uint16_t len;
    /* With its header */
    uint16_t total;
};

/* Header of a sequence, whose length is filled in once it is known */
static const uint8_t ble_br_sdp_empty_seq[] = { BLE_BR_SDP_DE_SEQ8, 0 };

static const struct ble_br_sdp_record *ble_br_sdp_records[MYNEWT_VAL(BLE_BREDR_SDP_MAX_RECORDS)];
static uint8_t ble_br_sdp_num_records;

/* A search of a service, as it was asked for */
struct ble_br_sdp_search {
    uint16_t conn_handle;
    uint16_t uuid16;
    /* Who asked: for the RFCOMM channel only, or for all of the service */
    ble_br_sdp_rfcomm_fn *cb;
    ble_br_sdp_service_fn *service_cb;
    void *cb_arg;
};

static struct {
    /* One search at a time, the first one: the rest waits for its turn */
    struct ble_br_sdp_search searches[MYNEWT_VAL(BLE_BREDR_SDP_MAX_SEARCHES)];
    uint8_t num_searches;
    bool active;
    struct ble_br_l2cap_chan *chan;
    uint16_t tid;
    uint8_t rounds;
    ble_npl_time_t exp;

    /* The attribute lists are taken as they come: the bytes that wait for
     * the rest of their header or of their attribute, where the lists are
     * at, and the bytes to come that are of no use
     */
    uint8_t buf[BLE_BR_SDP_CLIENT_BUF_SZ];
    uint16_t buf_len;
    uint8_t state;
    uint32_t skip;
    /* Bytes to come of the lists and of the record in course */
    uint32_t lists_left;
    uint32_t record_left;
    /* What the record in course told so far */
    struct ble_br_sdp_service service;
} ble_br_sdp_client;

/* Takes the header of an element: BLE_HS_EAGAIN if it is not all there */
static int
ble_br_sdp_elem_parse_hdr(const uint8_t *data, uint16_t len, uint8_t *type,
                          uint8_t *hdr_len, uint32_t *size)
{
    uint8_t size_len;
    int i;

    if (len < 1) {
        return BLE_HS_EAGAIN;
    }

    *type = data[0] & BLE_BR_SDP_DE_TYPE_MASK;

    *hdr_len = 1;
    if ((data[0] & BLE_BR_SDP_DE_SIZE_MASK) < BLE_BR_SDP_DE_SIZE_NEXT1) {
        *size = *type == BLE_BR_SDP_DE_NIL
                    ? 0
                    : 1U << (data[0] & BLE_BR_SDP_DE_SIZE_MASK);
    } else {
        size_len =
            1U << ((data[0] & BLE_BR_SDP_DE_SIZE_MASK) - BLE_BR_SDP_DE_SIZE_NEXT1);
        if (len < 1 + size_len) {
            return BLE_HS_EAGAIN;
        }
        *size = 0;
        for (i = 0; i < size_len; i++) {
            *size = (*size << 8) | data[1 + i];
        }
        *hdr_len += size_len;
    }

    return 0;
}

static int
ble_br_sdp_elem_parse(const uint8_t *data, uint16_t len, struct ble_br_sdp_elem *elem)
{
    uint32_t size;
    uint8_t hdr;

    if (ble_br_sdp_elem_parse_hdr(data, len, &elem->type, &hdr, &size) != 0 ||
        size > (uint32_t)(len - hdr)) {
        return BLE_HS_EBADDATA;
    }

    elem->data = data + hdr;
    elem->len = size;
    elem->total = hdr + size;

    return 0;
}

/* Takes the next element out of a sequence */
static int
ble_br_sdp_elem_next(struct ble_br_sdp_elem *seq, struct ble_br_sdp_elem *elem)
{
    int rc;

    rc = ble_br_sdp_elem_parse(seq->data, seq->len, elem);
    if (rc != 0) {
        return rc;
    }

    seq->data += elem->total;
    seq->len -= elem->total;

    return 0;
}

/* The 16-bit form of a UUID, 0 if it has none */
static uint16_t
ble_br_sdp_elem_uuid16(const struct ble_br_sdp_elem *elem)
{
    static const uint8_t base[] = {
        0x00, 0x00, 0x10, 0x00, 0x80, 0x00, 0x00, 0x80, 0x5f, 0x9b, 0x34, 0xfb,
    };

    if (elem->type != BLE_BR_SDP_DE_UUID) {
        return 0;
    }

    switch (elem->len) {
    case 2:
        return get_be16(elem->data);

    case 4:
        return get_be16(elem->data) == 0 ? get_be16(elem->data + 2) : 0;

    case 16:
        if (get_be16(elem->data) != 0 ||
            memcmp(elem->data + 4, base, sizeof(base)) != 0) {
            return 0;
        }
        return get_be16(elem->data + 2);

    default:
        return 0;
    }
}

static bool
ble_br_sdp_record_matches(const struct ble_br_sdp_record *record,
                          const struct ble_br_sdp_elem *pattern)
{
    struct ble_br_sdp_elem seq = *pattern;
    struct ble_br_sdp_elem elem;
    uint16_t uuid16;
    bool found;
    int i;

    if (seq.len == 0) {
        return false;
    }

    while (seq.len > 0) {
        if (ble_br_sdp_elem_next(&seq, &elem) != 0) {
            return false;
        }

        uuid16 = ble_br_sdp_elem_uuid16(&elem);
        found = false;
        for (i = 0; uuid16 != 0 && i < record->num_uuids; i++) {
            found = found || record->uuids[i] == uuid16;
        }
        if (!found) {
            return false;
        }
    }

    return true;
}

static bool
ble_br_sdp_attr_requested(const struct ble_br_sdp_elem *id_list, uint16_t id)
{
    struct ble_br_sdp_elem seq = *id_list;
    struct ble_br_sdp_elem elem;

    while (seq.len > 0) {
        if (ble_br_sdp_elem_next(&seq, &elem) != 0 || elem.type != BLE_BR_SDP_DE_UINT) {
            return false;
        }

        if (elem.len == 2 && get_be16(elem.data) == id) {
            return true;
        }
        if (elem.len == 4 && get_be16(elem.data) <= id &&
            id <= get_be16(elem.data + 2)) {
            return true;
        }
    }

    return false;
}

static int
ble_br_sdp_put(uint8_t *buf, uint16_t buf_sz, uint16_t *off,
               const uint8_t *data, uint16_t len)
{
    if (*off + len > buf_sz) {
        return BLE_HS_ENOMEM;
    }

    memcpy(buf + *off, data, len);
    *off += len;

    return 0;
}

/* Appends the requested attributes of a record, as a sequence */
static int
ble_br_sdp_put_record(uint8_t *buf, uint16_t buf_sz, uint16_t *off,
                      uint8_t idx, const struct ble_br_sdp_elem *id_list)
{
    const struct ble_br_sdp_record *record = ble_br_sdp_records[idx];
    const struct ble_br_sdp_attr *attr;
    uint8_t handle[1 + 4];
    uint8_t id[1 + 2];
    uint16_t start;
    int rc;
    int i;

    start = *off;
    rc = ble_br_sdp_put(buf, buf_sz, off, ble_br_sdp_empty_seq,
                        sizeof(ble_br_sdp_empty_seq));
    if (rc != 0) {
        return rc;
    }

    id[0] = BLE_BR_SDP_DE_UINT16;

    if (ble_br_sdp_attr_requested(id_list, BLE_BR_SDP_ATTR_RECORD_HANDLE)) {
        put_be16(&id[1], BLE_BR_SDP_ATTR_RECORD_HANDLE);
        handle[0] = BLE_BR_SDP_DE_UINT32;
        put_be32(&handle[1], BLE_BR_SDP_HANDLE_BASE + idx);
        rc = ble_br_sdp_put(buf, buf_sz, off, id, sizeof(id));
        if (rc == 0) {
            rc = ble_br_sdp_put(buf, buf_sz, off, handle, sizeof(handle));
        }
        if (rc != 0) {
            return rc;
        }
    }

    for (i = 0; i < record->num_attrs; i++) {
        attr = &record->attrs[i];
        if (!ble_br_sdp_attr_requested(id_list, attr->id)) {
            continue;
        }

        put_be16(&id[1], attr->id);
        rc = ble_br_sdp_put(buf, buf_sz, off, id, sizeof(id));
        if (rc == 0) {
            rc = ble_br_sdp_put(buf, buf_sz, off, attr->value, attr->value_len);
        }
        if (rc != 0) {
            return rc;
        }
    }

    buf[start + 1] = *off - start - 2;

    return 0;
}

static void
ble_br_sdp_rsp_tx(struct ble_br_l2cap_chan *chan, uint8_t pdu, uint16_t tid,
                  const uint8_t *params, uint16_t len)
{
    uint8_t hdr[BLE_BR_SDP_HDR_SZ];
    struct os_mbuf *om;

    om = ble_br_l2cap_alloc();
    if (om == NULL) {
        return;
    }

    hdr[0] = pdu;
    put_be16(&hdr[1], tid);
    put_be16(&hdr[3], len);

    if (os_mbuf_append(om, hdr, sizeof(hdr)) != 0 ||
        os_mbuf_append(om, params, len) != 0) {
        os_mbuf_free_chain(om);
        return;
    }

    ble_br_l2cap_send(chan, om);
}

static void
ble_br_sdp_error_tx(struct ble_br_l2cap_chan *chan, uint16_t tid, uint16_t code)
{
    uint8_t params[2];

    put_be16(params, code);
    ble_br_sdp_rsp_tx(chan, BLE_BR_SDP_PDU_ERROR_RSP, tid, params, sizeof(params));
}

static void
ble_br_sdp_server_search(struct ble_br_l2cap_chan *chan, uint16_t tid,
                         const uint8_t *data, uint16_t len)
{
    uint8_t rsp[4 + 4 * MYNEWT_VAL(BLE_BREDR_SDP_MAX_RECORDS) + 1];
    struct ble_br_sdp_elem pattern;
    uint16_t count;
    uint16_t max;
    int i;

    if (ble_br_sdp_elem_parse(data, len, &pattern) != 0 ||
        pattern.type != BLE_BR_SDP_DE_SEQ || len != pattern.total + 2 + 1 ||
        data[pattern.total + 2] != 0) {
        ble_br_sdp_error_tx(chan, tid, BLE_BR_SDP_ERR_INVALID_SYNTAX);
        return;
    }

    max = get_be16(data + pattern.total);
    count = 0;
    for (i = 0; i < ble_br_sdp_num_records && count < max; i++) {
        if (ble_br_sdp_record_matches(ble_br_sdp_records[i], &pattern)) {
            put_be32(&rsp[4 + 4 * count], BLE_BR_SDP_HANDLE_BASE + i);
            count++;
        }
    }

    put_be16(&rsp[0], count);
    put_be16(&rsp[2], count);
    rsp[4 + 4 * count] = 0;

    ble_br_sdp_rsp_tx(chan, BLE_BR_SDP_PDU_SEARCH_RSP, tid, rsp, 4 + 4 * count + 1);
}

/* Answers the two requests that return attributes */
static void
ble_br_sdp_server_attr(struct ble_br_l2cap_chan *chan, uint8_t pdu,
                       uint16_t tid, const uint8_t *data, uint16_t len)
{
    uint8_t rsp[2 + BLE_BR_SDP_SERVER_BUF_SZ + 1 + BLE_BR_SDP_CONT_LEN];
    uint8_t list[BLE_BR_SDP_SERVER_BUF_SZ];
    struct ble_br_sdp_elem pattern;
    struct ble_br_sdp_elem id_list;
    uint16_t list_len;
    uint16_t rsp_len;
    uint16_t offset;
    uint16_t chunk;
    uint16_t max;
    uint32_t idx;
    int rc;
    int i;

    idx = 0;
    if (pdu == BLE_BR_SDP_PDU_ATTR_REQ) {
        if (len < 4) {
            goto syntax;
        }
        idx = get_be32(data) - BLE_BR_SDP_HANDLE_BASE;
        if (idx >= ble_br_sdp_num_records) {
            ble_br_sdp_error_tx(chan, tid, BLE_BR_SDP_ERR_INVALID_HANDLE);
            return;
        }
        data += 4;
        len -= 4;
    } else {
        if (ble_br_sdp_elem_parse(data, len, &pattern) != 0 ||
            pattern.type != BLE_BR_SDP_DE_SEQ) {
            goto syntax;
        }
        data += pattern.total;
        len -= pattern.total;
    }

    if (len < 2) {
        goto syntax;
    }
    max = get_be16(data);
    if (max < BLE_BR_SDP_MAX_BYTES_MIN) {
        goto syntax;
    }
    data += 2;
    len -= 2;

    if (ble_br_sdp_elem_parse(data, len, &id_list) != 0 ||
        id_list.type != BLE_BR_SDP_DE_SEQ) {
        goto syntax;
    }
    data += id_list.total;
    len -= id_list.total;

    /* The length of the continuation state is always there */
    if (len < 1) {
        goto syntax;
    }

    offset = 0;
    if (len == 1 + BLE_BR_SDP_CONT_LEN && data[0] == BLE_BR_SDP_CONT_LEN) {
        offset = get_be16(&data[1]);
    } else if (len != 1 || data[0] != 0) {
        ble_br_sdp_error_tx(chan, tid, BLE_BR_SDP_ERR_INVALID_CONT);
        return;
    }

    list_len = 0;
    if (pdu == BLE_BR_SDP_PDU_ATTR_REQ) {
        rc = ble_br_sdp_put_record(list, sizeof(list), &list_len, idx, &id_list);
    } else {
        rc = ble_br_sdp_put(list, sizeof(list), &list_len,
                            ble_br_sdp_empty_seq, sizeof(ble_br_sdp_empty_seq));
        for (i = 0; rc == 0 && i < ble_br_sdp_num_records; i++) {
            if (ble_br_sdp_record_matches(ble_br_sdp_records[i], &pattern)) {
                rc = ble_br_sdp_put_record(list, sizeof(list), &list_len, i, &id_list);
            }
        }
        list[1] = list_len - 2;
    }
    if (rc != 0) {
        ble_br_sdp_error_tx(chan, tid, BLE_BR_SDP_ERR_NO_RESOURCES);
        return;
    }

    if (offset >= list_len) {
        ble_br_sdp_error_tx(chan, tid, BLE_BR_SDP_ERR_INVALID_CONT);
        return;
    }

    chunk = BLE_BR_MIN(list_len - offset, max);
    chunk = BLE_BR_MIN(chunk, ble_br_l2cap_chan_peer_mtu(chan) - BLE_BR_SDP_HDR_SZ -
                                  2 - 1 - BLE_BR_SDP_CONT_LEN);

    put_be16(&rsp[0], chunk);
    memcpy(&rsp[2], &list[offset], chunk);
    rsp_len = 2 + chunk;
    if (offset + chunk < list_len) {
        rsp[rsp_len++] = BLE_BR_SDP_CONT_LEN;
        put_be16(&rsp[rsp_len], offset + chunk);
        rsp_len += BLE_BR_SDP_CONT_LEN;
    } else {
        rsp[rsp_len++] = 0;
    }

    ble_br_sdp_rsp_tx(chan, pdu + 1, tid, rsp, rsp_len);
    return;

syntax:
    ble_br_sdp_error_tx(chan, tid, BLE_BR_SDP_ERR_INVALID_SYNTAX);
}

static void
ble_br_sdp_server_connected(struct ble_br_l2cap_chan *chan, int status, void *arg)
{
}

static void
ble_br_sdp_server_disconnected(struct ble_br_l2cap_chan *chan, void *arg)
{
}

static void
ble_br_sdp_server_recv(struct ble_br_l2cap_chan *chan, struct os_mbuf *om, void *arg)
{
    uint8_t buf[BLE_BR_SDP_SERVER_BUF_SZ];
    uint16_t len;
    uint16_t tid;

    len = OS_MBUF_PKTLEN(om);
    if (len < BLE_BR_SDP_HDR_SZ) {
        return;
    }
    os_mbuf_copydata(om, 0, BLE_BR_MIN(len, sizeof(buf)), buf);

    /* The peer waits for an answer, also to what the server does not take */
    tid = get_be16(&buf[1]);
    if (len > sizeof(buf)) {
        ble_br_sdp_error_tx(chan, tid, BLE_BR_SDP_ERR_NO_RESOURCES);
        return;
    }

    if (get_be16(&buf[3]) != len - BLE_BR_SDP_HDR_SZ) {
        ble_br_sdp_error_tx(chan, tid, BLE_BR_SDP_ERR_INVALID_SIZE);
        return;
    }

    switch (buf[0]) {
    case BLE_BR_SDP_PDU_SEARCH_REQ:
        ble_br_sdp_server_search(chan, tid, &buf[BLE_BR_SDP_HDR_SZ],
                                 len - BLE_BR_SDP_HDR_SZ);
        break;

    case BLE_BR_SDP_PDU_ATTR_REQ:
    case BLE_BR_SDP_PDU_SEARCH_ATTR_REQ:
        ble_br_sdp_server_attr(chan, buf[0], tid, &buf[BLE_BR_SDP_HDR_SZ],
                               len - BLE_BR_SDP_HDR_SZ);
        break;

    default:
        ble_br_sdp_error_tx(chan, tid, BLE_BR_SDP_ERR_INVALID_SYNTAX);
        break;
    }
}

static const struct ble_br_l2cap_chan_ops ble_br_sdp_server_ops = {
    .connected = ble_br_sdp_server_connected,
    .disconnected = ble_br_sdp_server_disconnected,
    .recv = ble_br_sdp_server_recv,
};

static int
ble_br_sdp_server_accept(uint16_t conn_handle,
                         const struct ble_br_l2cap_chan_ops **ops, void **arg)
{
    *ops = &ble_br_sdp_server_ops;
    *arg = NULL;

    return 0;
}

static struct ble_br_l2cap_server ble_br_sdp_l2cap_server = {
    .psm = BLE_BR_L2CAP_PSM_SDP,
    .accept = ble_br_sdp_server_accept,
};

int
ble_br_sdp_register(const struct ble_br_sdp_record *record)
{
    if (ble_br_sdp_num_records == MYNEWT_VAL(BLE_BREDR_SDP_MAX_RECORDS)) {
        return BLE_HS_ENOMEM;
    }

    ble_br_sdp_records[ble_br_sdp_num_records++] = record;

    return 0;
}

static void ble_br_sdp_client_next(void);

/* Takes a search out and tells who asked; service is NULL if it failed */
static void
ble_br_sdp_client_remove(int idx, int status, const struct ble_br_sdp_service *service)
{
    struct ble_br_sdp_search search = ble_br_sdp_client.searches[idx];

    ble_br_sdp_client.num_searches--;
    memmove(&ble_br_sdp_client.searches[idx], &ble_br_sdp_client.searches[idx + 1],
            (ble_br_sdp_client.num_searches - idx) * sizeof(search));

    if (search.service_cb != NULL) {
        search.service_cb(search.conn_handle, status, service, search.cb_arg);
    } else {
        search.cb(search.conn_handle, status,
                  service != NULL ? service->rfcomm_channel : 0, search.cb_arg);
    }
}

/* Ends the search in course, and starts the one that waited the longest */
static void
ble_br_sdp_client_done(int status, const struct ble_br_sdp_service *service)
{
    if (ble_br_sdp_client.chan != NULL) {
        ble_br_l2cap_disconnect(ble_br_sdp_client.chan);
        ble_br_sdp_client.chan = NULL;
    }

    ble_br_sdp_client.active = false;

    /* Who asked may ask for the next one from its callback */
    ble_br_sdp_client_remove(0, status, service);

    ble_br_sdp_client_next();
}

static int
ble_br_sdp_client_req_tx(const uint8_t *cont, uint8_t cont_len)
{
    /* How to reach the service, then what else its record tells */
    static const uint16_t attrs[] = {
        BLE_BR_SDP_ATTR_PROTOCOL_DESC_LIST,
        BLE_BR_SDP_ATTR_PROFILE_DESC_LIST,
        BLE_BR_SDP_ATTR_GOEP_L2CAP_PSM,
        BLE_BR_SDP_ATTR_PBAP_FEATURES,
    };
    const struct ble_br_sdp_search *search = &ble_br_sdp_client.searches[0];
    uint8_t req[BLE_BR_SDP_HDR_SZ + 5 + 2 + 2 +
                3 * (sizeof(attrs) / sizeof(attrs[0])) + 1 + BLE_BR_SDP_CONT_MAX_LEN];
    struct os_mbuf *om;
    uint8_t num_attrs;
    uint8_t *p;
    int i;

    if (++ble_br_sdp_client.rounds > BLE_BR_SDP_CLIENT_MAX_ROUNDS) {
        return BLE_HS_EBADDATA;
    }

    num_attrs = search->service_cb != NULL ? sizeof(attrs) / sizeof(attrs[0]) : 1;

    p = req;
    *p++ = BLE_BR_SDP_PDU_SEARCH_ATTR_REQ;
    put_be16(p, ++ble_br_sdp_client.tid);
    p += 2;
    put_be16(p, 5 + 2 + 2 + 3 * num_attrs + 1 + cont_len);
    p += 2;

    /* Records of the service */
    *p++ = BLE_BR_SDP_DE_SEQ8;
    *p++ = 3;
    *p++ = BLE_BR_SDP_DE_UUID16;
    put_be16(p, search->uuid16);
    p += 2;

    put_be16(p, BLE_BR_SDP_CLIENT_MAX_BYTES);
    p += 2;

    *p++ = BLE_BR_SDP_DE_SEQ8;
    *p++ = 3 * num_attrs;
    for (i = 0; i < num_attrs; i++) {
        *p++ = BLE_BR_SDP_DE_UINT16;
        put_be16(p, attrs[i]);
        p += 2;
    }

    *p++ = cont_len;
    memcpy(p, cont, cont_len);
    p += cont_len;

    om = ble_br_l2cap_alloc();
    if (om == NULL) {
        return BLE_HS_ENOMEM;
    }
    if (os_mbuf_append(om, req, p - req) != 0) {
        os_mbuf_free_chain(om);
        return BLE_HS_ENOMEM;
    }

    return ble_br_l2cap_send(ble_br_sdp_client.chan, om);
}

/* Finds the RFCOMM channel in a protocol descriptor list, if it has one */
static int
ble_br_sdp_client_parse_protocols(struct ble_br_sdp_elem *protocols, uint8_t *channel)
{
    struct ble_br_sdp_elem protocol;
    struct ble_br_sdp_elem elem;

    while (protocols->len > 0) {
        if (ble_br_sdp_elem_next(protocols, &protocol) != 0 ||
            protocol.type != BLE_BR_SDP_DE_SEQ ||
            ble_br_sdp_elem_next(&protocol, &elem) != 0) {
            return BLE_HS_EBADDATA;
        }

        if (ble_br_sdp_elem_uuid16(&elem) != BLE_BR_SDP_UUID_RFCOMM) {
            continue;
        }

        if (ble_br_sdp_elem_next(&protocol, &elem) == 0 &&
            elem.type == BLE_BR_SDP_DE_UINT && elem.len == 1) {
            *channel = elem.data[0];
            break;
        }
    }

    return 0;
}

/* The version in the first descriptor of a profile descriptor list, if any */
static uint16_t
ble_br_sdp_client_parse_profiles(struct ble_br_sdp_elem *profiles)
{
    struct ble_br_sdp_elem profile;
    struct ble_br_sdp_elem elem;

    if (ble_br_sdp_elem_next(profiles, &profile) != 0 ||
        profile.type != BLE_BR_SDP_DE_SEQ ||
        ble_br_sdp_elem_next(&profile, &elem) != 0 || elem.type != BLE_BR_SDP_DE_UUID ||
        ble_br_sdp_elem_next(&profile, &elem) != 0 ||
        elem.type != BLE_BR_SDP_DE_UINT || elem.len != 2) {
        return 0;
    }

    return get_be16(elem.data);
}

/* A PSM is odd, and its upper byte even; the ones of services start here */
static bool
ble_br_sdp_psm_is_dynamic(uint16_t psm)
{
    return psm >= BLE_BR_SDP_PSM_DYN_MIN && (psm & 0x0101) == 0x0001;
}

/* Takes what the attribute list of a record tells of its service */
static int
ble_br_sdp_client_parse_record(struct ble_br_sdp_elem *record,
                               struct ble_br_sdp_service *service)
{
    struct ble_br_sdp_elem value;
    struct ble_br_sdp_elem id;
    int rc;

    while (record->len > 0) {
        if (ble_br_sdp_elem_next(record, &id) != 0 || id.type != BLE_BR_SDP_DE_UINT ||
            id.len != 2 || ble_br_sdp_elem_next(record, &value) != 0) {
            return BLE_HS_EBADDATA;
        }

        switch (get_be16(id.data)) {
        case BLE_BR_SDP_ATTR_PROTOCOL_DESC_LIST:
            if (value.type == BLE_BR_SDP_DE_SEQ && service->rfcomm_channel == 0) {
                rc = ble_br_sdp_client_parse_protocols(&value, &service->rfcomm_channel);
                if (rc != 0) {
                    return rc;
                }
            }
            break;

        case BLE_BR_SDP_ATTR_PROFILE_DESC_LIST:
            if (value.type == BLE_BR_SDP_DE_SEQ) {
                service->profile_version = ble_br_sdp_client_parse_profiles(&value);
            }
            break;

        case BLE_BR_SDP_ATTR_GOEP_L2CAP_PSM:
            if (value.type == BLE_BR_SDP_DE_UINT && value.len == 2 &&
                ble_br_sdp_psm_is_dynamic(get_be16(value.data))) {
                service->goep_l2cap_psm = get_be16(value.data);
            }
            break;

        case BLE_BR_SDP_ATTR_PBAP_FEATURES:
            if (value.type == BLE_BR_SDP_DE_UINT && value.len == 4) {
                service->has_pbap_features = true;
                service->pbap_features = get_be32(value.data);
            }
            break;

        default:
            break;
        }
    }

    return 0;
}

static void
ble_br_sdp_client_consume(uint16_t len)
{
    ble_br_sdp_client.buf_len -= len;
    memmove(ble_br_sdp_client.buf, &ble_br_sdp_client.buf[len],
            ble_br_sdp_client.buf_len);
}

/*
 * Takes the next thing out of the attribute bytes that wait: the header of
 * the lists or of a record, or an attribute of a record. Returns
 * BLE_HS_EAGAIN if it is not all there yet and BLE_HS_EDONE once the service
 * is known: the first record that tells how to reach it, or none.
 */
static int
ble_br_sdp_client_step(void)
{
    struct ble_br_sdp_elem attr;
    uint32_t total;
    uint32_t size;
    uint8_t hdr_len;
    uint8_t type;
    int rc;

    switch (ble_br_sdp_client.state) {
    case BLE_BR_SDP_CLIENT_LISTS:
        rc = ble_br_sdp_elem_parse_hdr(ble_br_sdp_client.buf, ble_br_sdp_client.buf_len,
                                       &type, &hdr_len, &size);
        if (rc != 0) {
            return rc;
        }
        if (type != BLE_BR_SDP_DE_SEQ) {
            return BLE_HS_EBADDATA;
        }

        ble_br_sdp_client.lists_left = size;
        ble_br_sdp_client.state = BLE_BR_SDP_CLIENT_RECORD;
        ble_br_sdp_client_consume(hdr_len);
        return 0;

    case BLE_BR_SDP_CLIENT_RECORD:
        memset(&ble_br_sdp_client.service, 0, sizeof(ble_br_sdp_client.service));
        if (ble_br_sdp_client.lists_left == 0) {
            return BLE_HS_EDONE;
        }

        rc = ble_br_sdp_elem_parse_hdr(ble_br_sdp_client.buf, ble_br_sdp_client.buf_len,
                                       &type, &hdr_len, &size);
        if (rc != 0) {
            return rc;
        }
        if (type != BLE_BR_SDP_DE_SEQ || ble_br_sdp_client.lists_left < hdr_len ||
            size > ble_br_sdp_client.lists_left - hdr_len) {
            return BLE_HS_EBADDATA;
        }

        ble_br_sdp_client.lists_left -= hdr_len + size;
        ble_br_sdp_client.record_left = size;
        ble_br_sdp_client.state = BLE_BR_SDP_CLIENT_ATTR;
        ble_br_sdp_client_consume(hdr_len);
        return 0;

    default:
        if (ble_br_sdp_client.record_left == 0) {
            if (ble_br_sdp_client.service.rfcomm_channel != 0 ||
                ble_br_sdp_client.service.goep_l2cap_psm != 0) {
                return BLE_HS_EDONE;
            }
            ble_br_sdp_client.state = BLE_BR_SDP_CLIENT_RECORD;
            return 0;
        }

        /* The ID, then the value, whose header tells how long it is */
        if (ble_br_sdp_client.buf_len < BLE_BR_SDP_ATTR_ID_SZ) {
            return BLE_HS_EAGAIN;
        }
        if (ble_br_sdp_client.buf[0] != BLE_BR_SDP_DE_UINT16) {
            return BLE_HS_EBADDATA;
        }
        rc = ble_br_sdp_elem_parse_hdr(
            &ble_br_sdp_client.buf[BLE_BR_SDP_ATTR_ID_SZ],
            ble_br_sdp_client.buf_len - BLE_BR_SDP_ATTR_ID_SZ, &type, &hdr_len, &size);
        if (rc != 0) {
            return rc;
        }
        if (ble_br_sdp_client.record_left < BLE_BR_SDP_ATTR_ID_SZ + hdr_len ||
            size > ble_br_sdp_client.record_left - BLE_BR_SDP_ATTR_ID_SZ - hdr_len) {
            return BLE_HS_EBADDATA;
        }
        total = BLE_BR_SDP_ATTR_ID_SZ + hdr_len + size;

        /* An attribute larger than what the client holds has nothing the
         * client looks for
         */
        if (total > sizeof(ble_br_sdp_client.buf)) {
            ble_br_sdp_client.record_left -= total;
            ble_br_sdp_client.skip = total - ble_br_sdp_client.buf_len;
            ble_br_sdp_client.buf_len = 0;
            return 0;
        }

        if (ble_br_sdp_client.buf_len < total) {
            return BLE_HS_EAGAIN;
        }

        attr.type = BLE_BR_SDP_DE_SEQ;
        attr.data = ble_br_sdp_client.buf;
        attr.len = total;
        attr.total = total;
        rc = ble_br_sdp_client_parse_record(&attr, &ble_br_sdp_client.service);
        if (rc != 0) {
            return rc;
        }

        ble_br_sdp_client.record_left -= total;
        ble_br_sdp_client_consume(total);
        return 0;
    }
}

/*
 * Takes in the attribute bytes of a response. Returns 0 if the lists go on
 * and BLE_HS_EDONE once the service is known, which may be before they end.
 */
static int
ble_br_sdp_client_feed(const uint8_t *data, uint16_t len)
{
    uint16_t chunk;
    int rc;

    for (;;) {
        chunk = BLE_BR_MIN(len, ble_br_sdp_client.skip);
        ble_br_sdp_client.skip -= chunk;
        data += chunk;
        len -= chunk;
        if (ble_br_sdp_client.skip > 0) {
            return 0;
        }

        chunk = BLE_BR_MIN(len, sizeof(ble_br_sdp_client.buf) - ble_br_sdp_client.buf_len);
        memcpy(&ble_br_sdp_client.buf[ble_br_sdp_client.buf_len], data, chunk);
        ble_br_sdp_client.buf_len += chunk;
        data += chunk;
        len -= chunk;

        rc = ble_br_sdp_client_step();
        if (rc == BLE_HS_EAGAIN) {
            if (len == 0) {
                return 0;
            }
            if (chunk == 0) {
                return BLE_HS_EBADDATA;
            }
        } else if (rc != 0) {
            return rc;
        }
    }
}

static void
ble_br_sdp_client_connected(struct ble_br_l2cap_chan *chan, int status, void *arg)
{
    if (status != 0) {
        ble_br_sdp_client.chan = NULL;
        ble_br_sdp_client_done(status, NULL);
        return;
    }

    status = ble_br_sdp_client_req_tx(NULL, 0);
    if (status != 0) {
        ble_br_sdp_client_done(status, NULL);
    }
}

static void
ble_br_sdp_client_disconnected(struct ble_br_l2cap_chan *chan, void *arg)
{
    ble_br_sdp_client.chan = NULL;
    ble_br_sdp_client_done(BLE_HS_ENOTCONN, NULL);
}

static void
ble_br_sdp_client_recv(struct ble_br_l2cap_chan *chan, struct os_mbuf *om, void *arg)
{
    uint8_t buf[BLE_BR_SDP_HDR_SZ + 2 + BLE_BR_SDP_CLIENT_BUF_SZ + 1 + BLE_BR_SDP_CONT_MAX_LEN];
    struct ble_br_sdp_service service;
    uint16_t count;
    uint16_t len;
    uint8_t cont_len;
    int rc;

    len = OS_MBUF_PKTLEN(om);
    if (len < BLE_BR_SDP_HDR_SZ || len > sizeof(buf)) {
        goto err;
    }
    os_mbuf_copydata(om, 0, len, buf);

    if (get_be16(&buf[1]) != ble_br_sdp_client.tid) {
        return;
    }

    if (buf[0] != BLE_BR_SDP_PDU_SEARCH_ATTR_RSP ||
        get_be16(&buf[3]) != len - BLE_BR_SDP_HDR_SZ ||
        len < BLE_BR_SDP_HDR_SZ + 2 + 1) {
        goto err;
    }

    count = get_be16(&buf[BLE_BR_SDP_HDR_SZ]);
    if (count > len - BLE_BR_SDP_HDR_SZ - 2 - 1 || count > BLE_BR_SDP_CLIENT_MAX_BYTES) {
        goto err;
    }

    cont_len = buf[BLE_BR_SDP_HDR_SZ + 2 + count];
    if (cont_len > BLE_BR_SDP_CONT_MAX_LEN ||
        len != BLE_BR_SDP_HDR_SZ + 2 + count + 1 + cont_len) {
        goto err;
    }

    rc = ble_br_sdp_client_feed(&buf[BLE_BR_SDP_HDR_SZ + 2], count);
    if (rc == BLE_HS_EDONE) {
        service = ble_br_sdp_client.service;
        ble_br_sdp_client_done(0, &service);
        return;
    }

    /* Lists that end before they tell the service are cut short */
    if (rc != 0 || cont_len == 0) {
        goto err;
    }

    rc = ble_br_sdp_client_req_tx(&buf[BLE_BR_SDP_HDR_SZ + 2 + count + 1], cont_len);
    if (rc != 0) {
        goto err;
    }
    return;

err:
    ble_br_sdp_client_done(BLE_HS_EBADDATA, NULL);
}

static const struct ble_br_l2cap_chan_ops ble_br_sdp_client_ops = {
    .connected = ble_br_sdp_client_connected,
    .disconnected = ble_br_sdp_client_disconnected,
    .recv = ble_br_sdp_client_recv,
};

/* Starts the first search */
static int
ble_br_sdp_client_begin(void)
{
    int rc;

    ble_br_sdp_client.rounds = 0;
    ble_br_sdp_client.exp = ble_br_hs_deadline(BLE_BR_SDP_CLIENT_TIMEOUT);
    ble_br_sdp_client.buf_len = 0;
    ble_br_sdp_client.state = BLE_BR_SDP_CLIENT_LISTS;
    ble_br_sdp_client.skip = 0;

    rc = ble_br_l2cap_connect(ble_br_sdp_client.searches[0].conn_handle,
                              BLE_BR_L2CAP_PSM_SDP, BLE_BR_L2CAP_MODE_BASIC,
                              &ble_br_sdp_client_ops, NULL, &ble_br_sdp_client.chan);
    if (rc == 0) {
        ble_br_sdp_client.active = true;
    }

    return rc;
}

static void
ble_br_sdp_client_next(void)
{
    int rc;

    while (!ble_br_sdp_client.active && ble_br_sdp_client.num_searches > 0) {
        rc = ble_br_sdp_client_begin();
        if (rc != 0) {
            ble_br_sdp_client_remove(0, rc, NULL);
        }
    }
}

static int
ble_br_sdp_client_start(uint16_t conn_handle, uint16_t uuid16,
                        ble_br_sdp_rfcomm_fn *cb,
                        ble_br_sdp_service_fn *service_cb, void *cb_arg)
{
    struct ble_br_sdp_search *search;
    int rc;

    if (ble_br_sdp_client.num_searches == MYNEWT_VAL(BLE_BREDR_SDP_MAX_SEARCHES)) {
        return BLE_HS_EBUSY;
    }

    if (ble_br_conn_find(conn_handle) == NULL) {
        return BLE_HS_ENOTCONN;
    }

    search = &ble_br_sdp_client.searches[ble_br_sdp_client.num_searches++];
    search->conn_handle = conn_handle;
    search->uuid16 = uuid16;
    search->cb = cb;
    search->service_cb = service_cb;
    search->cb_arg = cb_arg;

    /* The one before it, if any, starts it once it is over */
    if (ble_br_sdp_client.num_searches > 1) {
        return 0;
    }

    rc = ble_br_sdp_client_begin();
    if (rc != 0) {
        ble_br_sdp_client.num_searches = 0;
    }

    return rc;
}

int
ble_br_sdp_find_rfcomm(uint16_t conn_handle, uint16_t uuid16,
                       ble_br_sdp_rfcomm_fn *cb, void *cb_arg)
{
    return ble_br_sdp_client_start(conn_handle, uuid16, cb, NULL, cb_arg);
}

int
ble_br_sdp_find_service(uint16_t conn_handle, uint16_t uuid16,
                        ble_br_sdp_service_fn *cb, void *cb_arg)
{
    return ble_br_sdp_client_start(conn_handle, uuid16, NULL, cb, cb_arg);
}

void
ble_br_sdp_timer(ble_npl_time_t now, int32_t *ticks)
{
    /* The search that comes next may be late from the start */
    while (ble_br_sdp_client.active &&
           ble_br_hs_expired(ble_br_sdp_client.exp, now, ticks)) {
        ble_br_sdp_client_done(BLE_HS_ETIMEOUT, NULL);
    }
}

void
ble_br_sdp_conn_broken(uint16_t conn_handle)
{
    int i;

    /* The search in course ends with its channel: the ones that wait, here */
    i = ble_br_sdp_client.active ? 1 : 0;
    while (i < ble_br_sdp_client.num_searches) {
        if (ble_br_sdp_client.searches[i].conn_handle == conn_handle) {
            ble_br_sdp_client_remove(i, BLE_HS_ENOTCONN, NULL);
            i = ble_br_sdp_client.active ? 1 : 0;
        } else {
            i++;
        }
    }
}

void
ble_br_sdp_init(void)
{
    ble_br_sdp_num_records = 0;
    memset(&ble_br_sdp_client, 0, sizeof(ble_br_sdp_client));

    ble_br_l2cap_server_register(&ble_br_sdp_l2cap_server);
}

#endif
