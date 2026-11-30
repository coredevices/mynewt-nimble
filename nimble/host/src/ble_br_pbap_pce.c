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
#include "host/ble_br_pbap_pce.h"
#include "ble_hs_priv.h"
#include "ble_br_priv.h"
#include "ble_br_sdp_priv.h"

/*
 * Version 1.2 of the profile takes OBEX over L2CAP, with a server that does
 * so; without it, the client is one of version 1.1.
 */
#if MYNEWT_VAL(BLE_BREDR_L2CAP_ERTM)
#define BLE_BR_PBAP_VERSION 0x0102
#else
#define BLE_BR_PBAP_VERSION 0x0101
#endif

/* Features of the client: download and browsing */
#define BLE_BR_PBAP_PCE_FEATURES 0x00000003

/* Tags of the application parameters */
#define BLE_BR_PBAP_TAG_ORDER             0x01
#define BLE_BR_PBAP_TAG_SEARCH_VALUE      0x02
#define BLE_BR_PBAP_TAG_SEARCH_ATTR       0x03
#define BLE_BR_PBAP_TAG_MAX_LIST_COUNT    0x04
#define BLE_BR_PBAP_TAG_LIST_START_OFFSET 0x05
#define BLE_BR_PBAP_TAG_FILTER            0x06
#define BLE_BR_PBAP_TAG_FORMAT            0x07
#define BLE_BR_PBAP_TAG_PHONEBOOK_SIZE    0x08
#define BLE_BR_PBAP_TAG_NEW_MISSED_CALLS  0x09
#define BLE_BR_PBAP_TAG_FEATURES          0x10

/* Order, search value and attribute, list count and offset, with tags */
#define BLE_BR_PBAP_PCE_APP_PARAMS_MAX_LEN                                    \
    (3 + 2 + BLE_BR_PBAP_PCE_SEARCH_MAX_LEN + 3 + 4 + 4)

/*
 * The connection is gone while the application is told so: it is not taken
 * again until it was told all.
 */
#define BLE_BR_PBAP_PCE_STATE_IDLE          0
#define BLE_BR_PBAP_PCE_STATE_SECURING      1
#define BLE_BR_PBAP_PCE_STATE_DISCOVERING   2
#define BLE_BR_PBAP_PCE_STATE_CONNECTING    3
#define BLE_BR_PBAP_PCE_STATE_CONNECTED     4
#define BLE_BR_PBAP_PCE_STATE_DISCONNECTING 5
#define BLE_BR_PBAP_PCE_STATE_CLOSING       6

/* Steps of an operation: to the root folder, down a folder, the object */
#define BLE_BR_PBAP_PCE_STEP_NONE 0
#define BLE_BR_PBAP_PCE_STEP_ROOT 1
#define BLE_BR_PBAP_PCE_STEP_DOWN 2
#define BLE_BR_PBAP_PCE_STEP_GET  3

static const uint8_t ble_br_pbap_pce_sdp_classes[] = {
    BLE_BR_SDP_DE_SEQ8,
    3,
    BLE_BR_SDP_DE_UUID16,
    BLE_BR_SDP_BE16(BLE_BR_SDP_UUID_PBAP_PCE),
};

static const uint8_t ble_br_pbap_pce_sdp_browse[] = {
    BLE_BR_SDP_DE_SEQ8,
    3,
    BLE_BR_SDP_DE_UUID16,
    BLE_BR_SDP_BE16(BLE_BR_SDP_UUID_PUBLIC_BROWSE_ROOT),
};

static const uint8_t ble_br_pbap_pce_sdp_profiles[] = {
    BLE_BR_SDP_DE_SEQ8,   8,
    BLE_BR_SDP_DE_SEQ8,   6,
    BLE_BR_SDP_DE_UUID16, BLE_BR_SDP_BE16(BLE_BR_SDP_UUID_PBAP),
    BLE_BR_SDP_DE_UINT16, BLE_BR_SDP_BE16(BLE_BR_PBAP_VERSION),
};

static const uint8_t ble_br_pbap_pce_sdp_name[] = {
    BLE_BR_SDP_DE_TEXT8, 8, 'P', 'B', 'A', 'P', ' ', 'P', 'C', 'E',
};

static const struct ble_br_sdp_attr ble_br_pbap_pce_sdp_attrs[] = {
    { BLE_BR_SDP_ATTR_SERVICE_CLASS_LIST, ble_br_pbap_pce_sdp_classes,
     sizeof(ble_br_pbap_pce_sdp_classes)  },
    { BLE_BR_SDP_ATTR_BROWSE_GROUP_LIST,  ble_br_pbap_pce_sdp_browse,
     sizeof(ble_br_pbap_pce_sdp_browse)   },
    { BLE_BR_SDP_ATTR_PROFILE_DESC_LIST,  ble_br_pbap_pce_sdp_profiles,
     sizeof(ble_br_pbap_pce_sdp_profiles) },
    { BLE_BR_SDP_ATTR_SERVICE_NAME,       ble_br_pbap_pce_sdp_name,
     sizeof(ble_br_pbap_pce_sdp_name)     },
};

static const uint16_t ble_br_pbap_pce_sdp_uuids[] = {
    BLE_BR_SDP_UUID_PBAP_PCE,
    BLE_BR_SDP_UUID_PBAP,
    BLE_BR_SDP_UUID_PUBLIC_BROWSE_ROOT,
};

static const struct ble_br_sdp_record ble_br_pbap_pce_sdp_record = {
    .attrs = ble_br_pbap_pce_sdp_attrs,
    .num_attrs =
        sizeof(ble_br_pbap_pce_sdp_attrs) / sizeof(ble_br_pbap_pce_sdp_attrs[0]),
    .uuids = ble_br_pbap_pce_sdp_uuids,
    .num_uuids =
        sizeof(ble_br_pbap_pce_sdp_uuids) / sizeof(ble_br_pbap_pce_sdp_uuids[0]),
};

/* What the session is for: 796135f0-f0c5-11d8-0966-0800200c9a66 */
static const uint8_t ble_br_pbap_pce_target[] = {
    0x79, 0x61, 0x35, 0xf0, 0xf0, 0xc5, 0x11, 0xd8,
    0x09, 0x66, 0x08, 0x00, 0x20, 0x0c, 0x9a, 0x66,
};

static const char ble_br_pbap_pce_type_phonebook[] = "x-bt/phonebook";
static const char ble_br_pbap_pce_type_listing[] = "x-bt/vcard-listing";
static const char ble_br_pbap_pce_type_vcard[] = "x-bt/vcard";

static const struct ble_br_pbap_pce_pull_params ble_br_pbap_pce_pull_all = {
    .max_list_count = BLE_BR_PBAP_PCE_LIST_COUNT_ALL,
};

static const struct ble_br_pbap_pce_pull_params ble_br_pbap_pce_pull_none = {
    .max_list_count = 0,
};

static const struct ble_br_pbap_pce_listing_params ble_br_pbap_pce_listing_all = {
    .max_list_count = BLE_BR_PBAP_PCE_LIST_COUNT_ALL,
};

/* The connection with one server */
struct ble_br_pbap_pce {
    uint8_t state;
    uint16_t conn_handle;
    struct ble_br_obex obex;
    /* The search for the server the connection waits for */
    uint32_t sdp_gen;
    /* Where the server is over RFCOMM, 0 if it is not */
    uint8_t rfcomm_channel;
    /* The features of the client, told to a server that tells its own */
    uint8_t connect_params[2 + 4];

    /* The folder the server is in, from the root */
    char cur_folder[BLE_BR_PBAP_PCE_NAME_MAX_LEN + 1];

    /* One operation at a time; its object waits for its folder */
    uint8_t step;
    bool aborting;
    char folder[BLE_BR_PBAP_PCE_NAME_MAX_LEN + 1];
    char name[BLE_BR_PBAP_PCE_NAME_MAX_LEN + 1];
    /* The type of the object, with its terminator */
    const char *type;
    uint8_t type_len;
    uint8_t app_params[BLE_BR_PBAP_PCE_APP_PARAMS_MAX_LEN];
    uint8_t app_params_len;

    /* What the server told of the object, a BLE_BR_PBAP_PCE_COMPLETE_F each */
    uint8_t rsp_flags;
    uint16_t phonebook_size;
    uint8_t new_missed_calls;

    /*
     * The response the pieces of the object are taken from, and what is
     * left of it; the application is asked before more is taken.
     */
    uint8_t rx_code;
    const uint8_t *rx_hdrs;
    uint16_t rx_hdrs_len;
    bool rx_busy;
    bool rx_wait;
};

static struct ble_br_pbap_pce ble_br_pbap_pce_conns[MYNEWT_VAL(BLE_BREDR_PBAP_PCE_MAX_CONNECTIONS)];

static ble_br_pbap_pce_event_fn *ble_br_pbap_pce_cb;
static void *ble_br_pbap_pce_cb_arg;

/* Counts the searches for a server, to tell the result of an old one */
static uint32_t ble_br_pbap_pce_sdp_gen;

static const struct ble_br_obex_ops ble_br_pbap_pce_obex_ops;

/* The connection with the server of an ACL connection, if any */
static struct ble_br_pbap_pce *
ble_br_pbap_pce_find(uint16_t conn_handle)
{
    struct ble_br_pbap_pce *pce;
    int i;

    for (i = 0; i < MYNEWT_VAL(BLE_BREDR_PBAP_PCE_MAX_CONNECTIONS); i++) {
        pce = &ble_br_pbap_pce_conns[i];
        if (pce->state != BLE_BR_PBAP_PCE_STATE_IDLE && pce->conn_handle == conn_handle) {
            return pce;
        }
    }

    return NULL;
}

/* Takes a connection that is free, in the state given */
static struct ble_br_pbap_pce *
ble_br_pbap_pce_alloc(uint16_t conn_handle, uint8_t state)
{
    struct ble_br_pbap_pce *pce;
    int i;

    for (i = 0; i < MYNEWT_VAL(BLE_BREDR_PBAP_PCE_MAX_CONNECTIONS); i++) {
        pce = &ble_br_pbap_pce_conns[i];
        if (pce->state == BLE_BR_PBAP_PCE_STATE_IDLE) {
            pce->state = state;
            pce->conn_handle = conn_handle;
            return pce;
        }
    }

    return NULL;
}

/* Ends the operation and tells the application */
static void
ble_br_pbap_pce_complete(struct ble_br_pbap_pce *pce, uint16_t conn_handle, int status)
{
    struct ble_br_pbap_pce_event event;

    memset(&event, 0, sizeof(event));
    event.type = BLE_BR_PBAP_PCE_EVENT_COMPLETE;
    event.conn_handle = conn_handle;
    event.complete.status = status;
    if (status == 0) {
        event.complete.flags = pce->rsp_flags;
        event.complete.phonebook_size = pce->phonebook_size;
        event.complete.new_missed_calls = pce->new_missed_calls;
    }

    /* The application may start the next one from its callback */
    pce->step = BLE_BR_PBAP_PCE_STEP_NONE;
    pce->aborting = false;
    pce->rx_wait = false;

    ble_br_pbap_pce_cb(&event, ble_br_pbap_pce_cb_arg);
}

/*
 * Forgets the server and tells the application: how the operation in course
 * ends or why the connection did not come up, and why the connection ended,
 * 0 if the application ended it.
 */
static void
ble_br_pbap_pce_close(struct ble_br_pbap_pce *pce, int status, int reason)
{
    struct ble_br_pbap_pce_event event;
    uint16_t conn_handle = pce->conn_handle;
    uint8_t state = pce->state;
    bool pending = pce->step != BLE_BR_PBAP_PCE_STEP_NONE;

    if (state == BLE_BR_PBAP_PCE_STATE_IDLE || state == BLE_BR_PBAP_PCE_STATE_CLOSING) {
        return;
    }

    pce->state = BLE_BR_PBAP_PCE_STATE_CLOSING;
    pce->cur_folder[0] = '\0';

    ble_br_obex_close(&pce->obex);
    ble_br_obex_set_flow_control(&pce->obex, false);

    /* The operation in course ends first, cut short if the session ended well */
    if (pending) {
        ble_br_pbap_pce_complete(pce, conn_handle,
                                 status == BLE_HS_EDONE ? BLE_HS_EPREEMPTED : status);
    }

    /* The application may connect again from its callback */
    pce->state = BLE_BR_PBAP_PCE_STATE_IDLE;
    pce->conn_handle = BLE_HS_CONN_HANDLE_NONE;

    memset(&event, 0, sizeof(event));
    if (state == BLE_BR_PBAP_PCE_STATE_CONNECTED ||
        state == BLE_BR_PBAP_PCE_STATE_DISCONNECTING) {
        event.type = BLE_BR_PBAP_PCE_EVENT_DISCONNECT;
        event.disconnect.reason = reason;
    } else {
        event.type = BLE_BR_PBAP_PCE_EVENT_CONNECT;
        event.connect.status = status;
    }
    event.conn_handle = conn_handle;

    ble_br_pbap_pce_cb(&event, ble_br_pbap_pce_cb_arg);
}

/* The folder to go down to next, a part of the path of the operation */
static const char *
ble_br_pbap_pce_next_folder(struct ble_br_pbap_pce *pce, uint16_t *len)
{
    const char *folder;
    const char *end;
    size_t cur_len;

    /* The server is somewhere along the path */
    cur_len = strlen(pce->cur_folder);
    folder = &pce->folder[cur_len];
    if (cur_len != 0) {
        folder++;
    }

    end = strchr(folder, '/');
    *len = end != NULL ? (size_t)(end - folder) : strlen(folder);

    return folder;
}

static int
ble_br_pbap_pce_step_tx(struct ble_br_pbap_pce *pce)
{
    struct ble_br_obex *obex = &pce->obex;
    struct ble_br_obex_buf buf;
    const char *folder;
    uint16_t len;
    int rc;

    switch (pce->step) {
    case BLE_BR_PBAP_PCE_STEP_ROOT:
        rc = ble_br_obex_req_begin(obex, BLE_BR_OBEX_OP_SETPATH,
                                   BLE_BR_OBEX_SETPATH_F_NO_CREATE, &buf);
        if (rc == 0) {
            rc = ble_br_obex_put_unicode(&buf, BLE_BR_OBEX_HDR_NAME, NULL, 0);
        }
        break;

    case BLE_BR_PBAP_PCE_STEP_DOWN:
        rc = ble_br_obex_req_begin(obex, BLE_BR_OBEX_OP_SETPATH,
                                   BLE_BR_OBEX_SETPATH_F_NO_CREATE, &buf);
        if (rc == 0) {
            folder = ble_br_pbap_pce_next_folder(pce, &len);
            rc = ble_br_obex_put_unicode(&buf, BLE_BR_OBEX_HDR_NAME, folder, len);
        }
        break;

    default:
        rc = ble_br_obex_req_begin(obex, BLE_BR_OBEX_OP_GET, 0, &buf);
        if (rc == 0) {
            rc = ble_br_obex_put_unicode(&buf, BLE_BR_OBEX_HDR_NAME, pce->name,
                                         strlen(pce->name));
        }
        if (rc == 0) {
            rc = ble_br_obex_put_bytes(&buf, BLE_BR_OBEX_HDR_TYPE, pce->type,
                                       pce->type_len);
        }
        if (rc == 0) {
            rc = ble_br_obex_put_bytes(&buf, BLE_BR_OBEX_HDR_APP_PARAMS,
                                       pce->app_params, pce->app_params_len);
        }
        break;
    }

    if (rc != 0) {
        return rc;
    }

    return ble_br_obex_req_send(obex, &buf);
}

/* The server went where it was asked to */
static void
ble_br_pbap_pce_setpath_done(struct ble_br_pbap_pce *pce)
{
    const char *folder;
    uint16_t len;
    size_t cur_len;

    if (pce->step == BLE_BR_PBAP_PCE_STEP_ROOT) {
        pce->cur_folder[0] = '\0';
    } else {
        folder = ble_br_pbap_pce_next_folder(pce, &len);
        cur_len = strlen(pce->cur_folder);
        if (cur_len != 0) {
            pce->cur_folder[cur_len++] = '/';
        }
        memcpy(&pce->cur_folder[cur_len], folder, len);
        pce->cur_folder[cur_len + len] = '\0';
    }

    if (strcmp(pce->cur_folder, pce->folder) == 0) {
        pce->step = BLE_BR_PBAP_PCE_STEP_GET;
    } else {
        pce->step = BLE_BR_PBAP_PCE_STEP_DOWN;
    }
}

/* Takes what the server tells of the object out of its parameters */
static void
ble_br_pbap_pce_rx_app_params(struct ble_br_pbap_pce *pce, const uint8_t *data,
                              uint16_t len)
{
    uint8_t tag;
    uint8_t tag_len;

    while (len >= 2) {
        tag = data[0];
        tag_len = data[1];
        data += 2;
        len -= 2;
        if (tag_len > len) {
            return;
        }

        if (tag == BLE_BR_PBAP_TAG_PHONEBOOK_SIZE && tag_len == 2) {
            pce->phonebook_size = get_be16(data);
            pce->rsp_flags |= BLE_BR_PBAP_PCE_COMPLETE_F_PHONEBOOK_SIZE;
        } else if (tag == BLE_BR_PBAP_TAG_NEW_MISSED_CALLS && tag_len == 1) {
            pce->new_missed_calls = data[0];
            pce->rsp_flags |= BLE_BR_PBAP_PCE_COMPLETE_F_NEW_MISSED_CALLS;
        }

        data += tag_len;
        len -= tag_len;
    }
}

/*
 * Gives the application the pieces of the object the response has, for as
 * long as it takes them, and goes on with the operation after the last one.
 */
static void
ble_br_pbap_pce_rx_body(struct ble_br_pbap_pce *pce)
{
    struct ble_br_pbap_pce_event event;
    struct ble_br_obex_hdr hdr;
    uint16_t conn_handle = pce->conn_handle;

    pce->rx_busy = true;

    while (!pce->aborting &&
           ble_br_obex_hdr_next(&pce->rx_hdrs, &pce->rx_hdrs_len, &hdr) == 0) {
        if (hdr.id == BLE_BR_OBEX_HDR_APP_PARAMS) {
            ble_br_pbap_pce_rx_app_params(pce, hdr.data, hdr.len);
            continue;
        }
        if ((hdr.id != BLE_BR_OBEX_HDR_BODY && hdr.id != BLE_BR_OBEX_HDR_END_OF_BODY) ||
            hdr.len == 0) {
            continue;
        }

        memset(&event, 0, sizeof(event));
        event.type = BLE_BR_PBAP_PCE_EVENT_DATA;
        event.conn_handle = conn_handle;
        event.data.data = hdr.data;
        event.data.len = hdr.len;

        /* The application may ask for the next one from its callback */
        pce->rx_wait = pce->obex.manual;
        ble_br_pbap_pce_cb(&event, ble_br_pbap_pce_cb_arg);

        /* It may have ended the connection, or not want more yet */
        if (pce->step == BLE_BR_PBAP_PCE_STEP_NONE || pce->rx_wait) {
            pce->rx_busy = false;
            return;
        }
    }

    pce->rx_busy = false;

    if (pce->rx_code == BLE_BR_OBEX_RSP_SUCCESS) {
        ble_br_pbap_pce_complete(pce, conn_handle,
                                 pce->aborting ? BLE_HS_EPREEMPTED : 0);
    } else if (!pce->aborting) {
        /* Not needed if the session asks for the next part itself */
        ble_br_obex_next(&pce->obex);
    }
}

static void
ble_br_pbap_pce_obex_response(struct ble_br_obex *obex, uint8_t code,
                              const uint8_t *hdrs, uint16_t hdrs_len, void *arg)
{
    struct ble_br_pbap_pce *pce = arg;
    uint16_t conn_handle = pce->conn_handle;
    int rc;

    if (pce->step == BLE_BR_PBAP_PCE_STEP_NONE) {
        return;
    }

    if (pce->step != BLE_BR_PBAP_PCE_STEP_GET) {
        if (code != BLE_BR_OBEX_RSP_SUCCESS) {
            ble_br_pbap_pce_complete(pce, conn_handle, ble_br_obex_rsp_status(code));
            return;
        }

        ble_br_pbap_pce_setpath_done(pce);
        if (pce->aborting) {
            ble_br_pbap_pce_complete(pce, conn_handle, BLE_HS_EPREEMPTED);
            return;
        }

        rc = ble_br_pbap_pce_step_tx(pce);
        if (rc != 0) {
            ble_br_pbap_pce_complete(pce, conn_handle, rc);
        }
        return;
    }

    if (pce->aborting) {
        ble_br_pbap_pce_complete(pce, conn_handle, BLE_HS_EPREEMPTED);
        return;
    }

    if (code != BLE_BR_OBEX_RSP_CONTINUE && code != BLE_BR_OBEX_RSP_SUCCESS) {
        ble_br_pbap_pce_complete(pce, conn_handle, ble_br_obex_rsp_status(code));
        return;
    }

    /* The response stays as it is until the next one is asked for */
    pce->rx_code = code;
    pce->rx_hdrs = hdrs;
    pce->rx_hdrs_len = hdrs_len;
    ble_br_pbap_pce_rx_body(pce);
}

/* Opens the session: over L2CAP with a server that is there, else over RFCOMM */
static int
ble_br_pbap_pce_obex_connect(struct ble_br_pbap_pce *pce, uint16_t psm)
{
    int rc;

#if MYNEWT_VAL(BLE_BREDR_L2CAP_ERTM)
    if (psm != 0) {
        rc = ble_br_obex_connect_l2cap(&pce->obex, pce->conn_handle, psm,
                                       ble_br_pbap_pce_target,
                                       sizeof(ble_br_pbap_pce_target));
        if (rc == 0) {
            return 0;
        }
    }
#endif

    if (pce->rfcomm_channel == 0) {
        return BLE_HS_ENOENT;
    }

    rc = ble_br_obex_connect(&pce->obex, pce->conn_handle, pce->rfcomm_channel,
                             ble_br_pbap_pce_target, sizeof(ble_br_pbap_pce_target));

    return rc;
}

static void
ble_br_pbap_pce_obex_connected(struct ble_br_obex *obex, int status, void *arg)
{
    struct ble_br_pbap_pce *pce = arg;
    struct ble_br_pbap_pce_event event;

    if (pce->state != BLE_BR_PBAP_PCE_STATE_CONNECTING) {
        return;
    }

    if (status != 0) {
        /*
         * A server there is no channel to over L2CAP is tried over RFCOMM,
         * unless the connection is gone. One that got the request for a
         * session is not asked again: its user would be, too.
         */
        if (obex->transport == BLE_BR_OBEX_TRANSPORT_L2CAP && obex->open_failed &&
            status != BLE_HS_ENOTCONN && ble_br_pbap_pce_obex_connect(pce, 0) == 0) {
            return;
        }

        ble_br_pbap_pce_close(pce, status, status);
        return;
    }

    pce->state = BLE_BR_PBAP_PCE_STATE_CONNECTED;
    pce->step = BLE_BR_PBAP_PCE_STEP_NONE;
    pce->aborting = false;
    pce->cur_folder[0] = '\0';

    memset(&event, 0, sizeof(event));
    event.type = BLE_BR_PBAP_PCE_EVENT_CONNECT;
    event.conn_handle = pce->conn_handle;
    event.connect.transport = obex->transport == BLE_BR_OBEX_TRANSPORT_L2CAP
                                  ? BLE_BR_PBAP_PCE_TRANSPORT_L2CAP
                                  : BLE_BR_PBAP_PCE_TRANSPORT_RFCOMM;
    ble_br_pbap_pce_cb(&event, ble_br_pbap_pce_cb_arg);
}

static void
ble_br_pbap_pce_obex_disconnected(struct ble_br_obex *obex, int status, void *arg)
{
    struct ble_br_pbap_pce *pce = arg;

    /* The application asked for it if the server was told */
    ble_br_pbap_pce_close(
        pce, status, pce->state == BLE_BR_PBAP_PCE_STATE_DISCONNECTING ? 0 : status);
}

static const struct ble_br_obex_ops ble_br_pbap_pce_obex_ops = {
    .connected = ble_br_pbap_pce_obex_connected,
    .disconnected = ble_br_pbap_pce_obex_disconnected,
    .response = ble_br_pbap_pce_obex_response,
};

/*
 * Whether a PSM is one a service may have: odd, with an even upper byte,
 * and not one of the fixed ones.
 */
static bool
ble_br_pbap_pce_psm_valid(uint16_t psm)
{
    return (psm & 0x0101) == 0x0001 && psm >= 0x1001;
}

static void
ble_br_pbap_pce_sdp_done(uint16_t conn_handle, int status,
                         const struct ble_br_sdp_service *service, void *arg)
{
    struct ble_br_pbap_pce *pce;
    uint16_t psm;

    /* A search outlives the connection that started it */
    pce = ble_br_pbap_pce_find(conn_handle);
    if (pce == NULL || pce->state != BLE_BR_PBAP_PCE_STATE_DISCOVERING ||
        pce->sdp_gen != (uint32_t)(uintptr_t)arg) {
        return;
    }

    if (status == 0) {
        pce->state = BLE_BR_PBAP_PCE_STATE_CONNECTING;
        pce->rfcomm_channel = service->rfcomm_channel;
        psm = ble_br_pbap_pce_psm_valid(service->goep_l2cap_psm) ? service->goep_l2cap_psm
                                                                 : 0;

        /* A server that tells its features is told the ones of the client */
        if (service->has_pbap_features) {
            pce->connect_params[0] = BLE_BR_PBAP_TAG_FEATURES;
            pce->connect_params[1] = 4;
            put_be32(&pce->connect_params[2], BLE_BR_PBAP_PCE_FEATURES);
            ble_br_obex_set_app_params(&pce->obex, pce->connect_params,
                                       sizeof(pce->connect_params));
        } else {
            ble_br_obex_set_app_params(&pce->obex, NULL, 0);
        }

        status = ble_br_pbap_pce_obex_connect(pce, psm);
    }
    if (status != 0) {
        ble_br_pbap_pce_close(pce, status, status);
    }
}

static int
ble_br_pbap_pce_discover(struct ble_br_pbap_pce *pce)
{
    pce->state = BLE_BR_PBAP_PCE_STATE_DISCOVERING;
    pce->sdp_gen = ++ble_br_pbap_pce_sdp_gen;

    return ble_br_sdp_find_service(pce->conn_handle, BLE_BR_SDP_UUID_PBAP_PSE,
                                   ble_br_pbap_pce_sdp_done,
                                   (void *)(uintptr_t)pce->sdp_gen);
}

void
ble_br_pbap_pce_enc_change(uint16_t conn_handle, int status)
{
    struct ble_br_pbap_pce *pce;

    pce = ble_br_pbap_pce_find(conn_handle);
    if (pce == NULL || pce->state != BLE_BR_PBAP_PCE_STATE_SECURING) {
        return;
    }

    if (status == 0) {
        status = ble_br_pbap_pce_discover(pce);
    }
    if (status != 0) {
        ble_br_pbap_pce_close(pce, status, status);
    }
}

void
ble_br_pbap_pce_timer(ble_npl_time_t now, int32_t *ticks)
{
    int i;

    for (i = 0; i < MYNEWT_VAL(BLE_BREDR_PBAP_PCE_MAX_CONNECTIONS); i++) {
        ble_br_obex_timer(&ble_br_pbap_pce_conns[i].obex, now, ticks);
    }
}

void
ble_br_pbap_pce_conn_broken(uint16_t conn_handle)
{
    struct ble_br_pbap_pce *pce;

    pce = ble_br_pbap_pce_find(conn_handle);
    if (pce != NULL) {
        ble_br_pbap_pce_close(pce, BLE_HS_ENOTCONN, BLE_HS_ENOTCONN);
    }
}

static int
ble_br_pbap_pce_connect_call(void *arg)
{
    struct ble_br_pbap_pce *pce;
    struct ble_br_conn *conn;
    int rc;

    if (ble_br_pbap_pce_cb == NULL) {
        return BLE_HS_ENOTSUP;
    }

    conn = ble_br_conn_find(*(uint16_t *)arg);
    if (conn == NULL) {
        return BLE_HS_ENOTCONN;
    }

    pce = ble_br_pbap_pce_find(conn->handle);
    if (pce != NULL) {
        return pce->state == BLE_BR_PBAP_PCE_STATE_CLOSING ? BLE_HS_EBUSY
                                                           : BLE_HS_EALREADY;
    }

    pce = ble_br_pbap_pce_alloc(conn->handle, BLE_BR_PBAP_PCE_STATE_SECURING);
    if (pce == NULL) {
        return BLE_HS_ENOMEM;
    }

    if (conn->sec_state.encrypted) {
        rc = ble_br_pbap_pce_discover(pce);
    } else {
        rc = ble_br_gap_security_initiate_conn(conn);
    }

    if (rc != 0) {
        pce->state = BLE_BR_PBAP_PCE_STATE_IDLE;
        pce->conn_handle = BLE_HS_CONN_HANDLE_NONE;
    }

    return rc;
}

int
ble_br_pbap_pce_connect(uint16_t conn_handle)
{
    return ble_br_hs_call(ble_br_pbap_pce_connect_call, &conn_handle);
}

static int
ble_br_pbap_pce_disconnect_call(void *arg)
{
    struct ble_br_pbap_pce *pce;

    pce = ble_br_pbap_pce_find(*(uint16_t *)arg);
    if (pce == NULL || pce->state == BLE_BR_PBAP_PCE_STATE_CLOSING) {
        return BLE_HS_ENOTCONN;
    }

    if (pce->state == BLE_BR_PBAP_PCE_STATE_DISCONNECTING) {
        return BLE_HS_EALREADY;
    }

    /* The server is told, when it is its turn to listen */
    if (pce->state == BLE_BR_PBAP_PCE_STATE_CONNECTED &&
        ble_br_obex_disconnect(&pce->obex) == 0) {
        pce->state = BLE_BR_PBAP_PCE_STATE_DISCONNECTING;
        return 0;
    }

    ble_br_pbap_pce_close(
        pce, pce->state == BLE_BR_PBAP_PCE_STATE_CONNECTED ? BLE_HS_EPREEMPTED : BLE_HS_EDONE,
        0);

    return 0;
}

int
ble_br_pbap_pce_disconnect(uint16_t conn_handle)
{
    return ble_br_hs_call(ble_br_pbap_pce_disconnect_call, &conn_handle);
}

/* Whether a path is made of folder names with a slash in between */
static bool
ble_br_pbap_pce_path_valid(const char *path)
{
    size_t len;

    len = strlen(path);
    if (len > BLE_BR_PBAP_PCE_NAME_MAX_LEN) {
        return false;
    }

    return len == 0 ||
           (path[0] != '/' && path[len - 1] != '/' && strstr(path, "//") == NULL);
}

static uint8_t *
ble_br_pbap_pce_put_tag(uint8_t *p, uint8_t tag, uint8_t len)
{
    p[0] = tag;
    p[1] = len;

    return &p[2];
}

static uint8_t *
ble_br_pbap_pce_put_tag8(uint8_t *p, uint8_t tag, uint8_t val)
{
    p = ble_br_pbap_pce_put_tag(p, tag, sizeof(val));
    p[0] = val;

    return &p[sizeof(val)];
}

static uint8_t *
ble_br_pbap_pce_put_tag16(uint8_t *p, uint8_t tag, uint16_t val)
{
    p = ble_br_pbap_pce_put_tag(p, tag, sizeof(val));
    put_be16(p, val);

    return &p[sizeof(val)];
}

static uint8_t *
ble_br_pbap_pce_put_tag64(uint8_t *p, uint8_t tag, uint64_t val)
{
    p = ble_br_pbap_pce_put_tag(p, tag, sizeof(val));
    put_be64(p, val);

    return &p[sizeof(val)];
}

struct ble_br_pbap_pce_pull_arg {
    uint16_t conn_handle;
    /* NULL for an object named from the root */
    const char *folder;
    const char *name;
    const char *type;
    uint8_t type_len;
    const struct ble_br_pbap_pce_pull_params *pull;
    const struct ble_br_pbap_pce_listing_params *listing;
};

static int
ble_br_pbap_pce_pull_call(void *arg)
{
    const struct ble_br_pbap_pce_pull_arg *args = arg;
    struct ble_br_pbap_pce *pce;
    size_t search_len;
    uint8_t *p;
    int rc;

    pce = ble_br_pbap_pce_find(args->conn_handle);
    if (pce == NULL || pce->state != BLE_BR_PBAP_PCE_STATE_CONNECTED) {
        return BLE_HS_ENOTCONN;
    }

    if (pce->step != BLE_BR_PBAP_PCE_STEP_NONE) {
        return BLE_HS_EBUSY;
    }

    p = pce->app_params;
    if (args->listing != NULL) {
        p = ble_br_pbap_pce_put_tag8(p, BLE_BR_PBAP_TAG_ORDER, args->listing->order);

        search_len = args->listing->search_value != NULL
                         ? strlen(args->listing->search_value)
                         : 0;
        if (search_len > BLE_BR_PBAP_PCE_SEARCH_MAX_LEN) {
            return BLE_HS_EINVAL;
        }
        if (search_len != 0) {
            /* The text goes with no terminator */
            p = ble_br_pbap_pce_put_tag(p, BLE_BR_PBAP_TAG_SEARCH_VALUE, search_len);
            memcpy(p, args->listing->search_value, search_len);
            p += search_len;
            p = ble_br_pbap_pce_put_tag8(p, BLE_BR_PBAP_TAG_SEARCH_ATTR,
                                         args->listing->search_attr);
        }

        p = ble_br_pbap_pce_put_tag16(p, BLE_BR_PBAP_TAG_MAX_LIST_COUNT,
                                      args->listing->max_list_count);
        p = ble_br_pbap_pce_put_tag16(p, BLE_BR_PBAP_TAG_LIST_START_OFFSET,
                                      args->listing->list_start_offset);
    } else {
        p = ble_br_pbap_pce_put_tag64(p, BLE_BR_PBAP_TAG_FILTER, args->pull->filter);
        p = ble_br_pbap_pce_put_tag8(p, BLE_BR_PBAP_TAG_FORMAT, args->pull->format);

        /* One entry has no list to take a part of */
        if (args->folder == NULL) {
            p = ble_br_pbap_pce_put_tag16(p, BLE_BR_PBAP_TAG_MAX_LIST_COUNT,
                                          args->pull->max_list_count);
            p = ble_br_pbap_pce_put_tag16(p, BLE_BR_PBAP_TAG_LIST_START_OFFSET,
                                          args->pull->list_start_offset);
        }
    }
    pce->app_params_len = p - pce->app_params;

    strcpy(pce->name, args->name);
    pce->type = args->type;
    pce->type_len = args->type_len;
    pce->rsp_flags = 0;
    pce->phonebook_size = 0;
    pce->new_missed_calls = 0;
    pce->aborting = false;

    if (args->folder == NULL || strcmp(args->folder, pce->cur_folder) == 0) {
        pce->step = BLE_BR_PBAP_PCE_STEP_GET;
    } else {
        /* The way to a folder starts at the root */
        strcpy(pce->folder, args->folder);
        pce->step = BLE_BR_PBAP_PCE_STEP_ROOT;
    }

    rc = ble_br_pbap_pce_step_tx(pce);
    if (rc != 0) {
        pce->step = BLE_BR_PBAP_PCE_STEP_NONE;
    }

    return rc;
}

int
ble_br_pbap_pce_pull_phonebook(uint16_t conn_handle, const char *name,
                               const struct ble_br_pbap_pce_pull_params *params)
{
    struct ble_br_pbap_pce_pull_arg args = {
        .conn_handle = conn_handle,
        .name = name,
        .type = ble_br_pbap_pce_type_phonebook,
        .type_len = sizeof(ble_br_pbap_pce_type_phonebook),
        .pull = params != NULL ? params : &ble_br_pbap_pce_pull_all,
    };

    if (name == NULL || name[0] == '\0' || !ble_br_pbap_pce_path_valid(name) ||
        args.pull->format > BLE_BR_PBAP_PCE_FORMAT_VCARD30) {
        return BLE_HS_EINVAL;
    }

    return ble_br_hs_call(ble_br_pbap_pce_pull_call, &args);
}

int
ble_br_pbap_pce_pull_phonebook_size(uint16_t conn_handle, const char *name)
{
    return ble_br_pbap_pce_pull_phonebook(conn_handle, name, &ble_br_pbap_pce_pull_none);
}

int
ble_br_pbap_pce_pull_vcard_listing(uint16_t conn_handle, const char *folder,
                                   const struct ble_br_pbap_pce_listing_params *params)
{
    struct ble_br_pbap_pce_pull_arg args = {
        .conn_handle = conn_handle,
        .folder = folder,
        .name = "",
        .type = ble_br_pbap_pce_type_listing,
        .type_len = sizeof(ble_br_pbap_pce_type_listing),
        .listing = params != NULL ? params : &ble_br_pbap_pce_listing_all,
    };

    if (folder == NULL || !ble_br_pbap_pce_path_valid(folder) ||
        args.listing->order > BLE_BR_PBAP_PCE_ORDER_PHONETICAL ||
        args.listing->search_attr > BLE_BR_PBAP_PCE_SEARCH_SOUND) {
        return BLE_HS_EINVAL;
    }

    return ble_br_hs_call(ble_br_pbap_pce_pull_call, &args);
}

int
ble_br_pbap_pce_pull_vcard_entry(uint16_t conn_handle, const char *folder,
                                 const char *entry_name, uint64_t filter,
                                 uint8_t format)
{
    struct ble_br_pbap_pce_pull_params params = {
        .filter = filter,
        .format = format,
    };
    struct ble_br_pbap_pce_pull_arg args = {
        .conn_handle = conn_handle,
        .folder = folder,
        .name = entry_name,
        .type = ble_br_pbap_pce_type_vcard,
        .type_len = sizeof(ble_br_pbap_pce_type_vcard),
        .pull = &params,
    };

    if (folder == NULL || !ble_br_pbap_pce_path_valid(folder) || entry_name == NULL ||
        entry_name[0] == '\0' || strlen(entry_name) > BLE_BR_PBAP_PCE_NAME_MAX_LEN ||
        strchr(entry_name, '/') != NULL || format > BLE_BR_PBAP_PCE_FORMAT_VCARD30) {
        return BLE_HS_EINVAL;
    }

    return ble_br_hs_call(ble_br_pbap_pce_pull_call, &args);
}

static int
ble_br_pbap_pce_abort_call(void *arg)
{
    struct ble_br_pbap_pce *pce;

    pce = ble_br_pbap_pce_find(*(uint16_t *)arg);
    if (pce == NULL || pce->state != BLE_BR_PBAP_PCE_STATE_CONNECTED) {
        return BLE_HS_ENOTCONN;
    }

    if (pce->step == BLE_BR_PBAP_PCE_STEP_NONE) {
        return BLE_HS_ENOENT;
    }

    if (pce->aborting) {
        return BLE_HS_EALREADY;
    }

    /* A change of folder runs to its end, and the object is not asked for */
    pce->aborting = true;
    if (pce->step != BLE_BR_PBAP_PCE_STEP_GET) {
        return 0;
    }

    /* The application takes no more of an object the server sent all of */
    if (pce->rx_wait && !pce->rx_busy && pce->rx_code == BLE_BR_OBEX_RSP_SUCCESS) {
        ble_br_pbap_pce_complete(pce, pce->conn_handle, BLE_HS_EPREEMPTED);
        return 0;
    }

    pce->rx_wait = false;
    ble_br_obex_abort(&pce->obex);

    return 0;
}

int
ble_br_pbap_pce_abort(uint16_t conn_handle)
{
    return ble_br_hs_call(ble_br_pbap_pce_abort_call, &conn_handle);
}

struct ble_br_pbap_pce_flow_arg {
    uint16_t conn_handle;
    bool manual;
};

static int
ble_br_pbap_pce_flow_control_call(void *arg)
{
    const struct ble_br_pbap_pce_flow_arg *args = arg;
    struct ble_br_pbap_pce *pce;

    pce = ble_br_pbap_pce_find(args->conn_handle);
    if (pce == NULL || pce->state == BLE_BR_PBAP_PCE_STATE_CLOSING) {
        return BLE_HS_ENOTCONN;
    }

    if (pce->step != BLE_BR_PBAP_PCE_STEP_NONE) {
        return BLE_HS_EBUSY;
    }

    ble_br_obex_set_flow_control(&pce->obex, args->manual);

    return 0;
}

int
ble_br_pbap_pce_set_flow_control(uint16_t conn_handle, bool manual)
{
    struct ble_br_pbap_pce_flow_arg args = {
        .conn_handle = conn_handle,
        .manual = manual,
    };

    return ble_br_hs_call(ble_br_pbap_pce_flow_control_call, &args);
}

static int
ble_br_pbap_pce_next_call(void *arg)
{
    struct ble_br_pbap_pce *pce;

    pce = ble_br_pbap_pce_find(*(uint16_t *)arg);
    if (pce == NULL || pce->state != BLE_BR_PBAP_PCE_STATE_CONNECTED) {
        return BLE_HS_ENOTCONN;
    }

    if (!pce->rx_wait) {
        return BLE_HS_EALREADY;
    }

    /* From the callback, what is left comes once it returns */
    pce->rx_wait = false;
    if (!pce->rx_busy) {
        ble_br_pbap_pce_rx_body(pce);
    }

    return 0;
}

int
ble_br_pbap_pce_next(uint16_t conn_handle)
{
    return ble_br_hs_call(ble_br_pbap_pce_next_call, &conn_handle);
}

void
ble_br_pbap_pce_reset(void)
{
    struct ble_br_pbap_pce *pce;
    int i;

    memset(ble_br_pbap_pce_conns, 0, sizeof(ble_br_pbap_pce_conns));
    for (i = 0; i < MYNEWT_VAL(BLE_BREDR_PBAP_PCE_MAX_CONNECTIONS); i++) {
        pce = &ble_br_pbap_pce_conns[i];
        pce->conn_handle = BLE_HS_CONN_HANDLE_NONE;
        ble_br_obex_init(&pce->obex, &ble_br_pbap_pce_obex_ops, pce);
    }

    ble_br_pbap_pce_cb = NULL;
    ble_br_pbap_pce_cb_arg = NULL;
}

int
ble_br_pbap_pce_init(ble_br_pbap_pce_event_fn *cb, void *cb_arg)
{
    if (cb == NULL) {
        return BLE_HS_EINVAL;
    }

    ble_br_pbap_pce_reset();
    ble_br_pbap_pce_cb = cb;
    ble_br_pbap_pce_cb_arg = cb_arg;

    return ble_br_sdp_register(&ble_br_pbap_pce_sdp_record);
}

#endif
