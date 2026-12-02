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

#ifndef H_BLE_BR_PRIV_
#define H_BLE_BR_PRIV_

#include <stdbool.h>
#include <stdint.h>
#include "syscfg/syscfg.h"
#include "os/os.h"
#include "nimble/hci_common.h"
#include "host/ble_br_gap.h"
#include "host/ble_gap.h"

#ifdef __cplusplus
extern "C" {
#endif

#define BLE_BR_MIN(a, b) ((a) < (b) ? (a) : (b))

struct ble_hci_ev;
struct ble_hci_ev_disconn_cmp;
struct ble_hci_ev_enrypt_chg;

/*
 * All BR/EDR state belongs to the host task: events are handled there, and
 * the API hops to it with ble_br_hs_call().
 */

/* Host integration (ble_br_hs.c) */

void ble_br_hs_init(void);
void ble_br_hs_reset(void);
void ble_br_hs_set_features(uint64_t features);
uint64_t ble_br_hs_event_mask(void);
int ble_br_hs_set_buf_sz(uint16_t pktlen, uint16_t max_pkts, bool shared);
int ble_br_hs_startup(void);
int ble_br_hs_rx_evt(const struct ble_hci_ev *ev);
int ble_br_hs_rx_disconn_cmp(const struct ble_hci_ev_disconn_cmp *ev);
int ble_br_hs_rx_enc_change(const struct ble_hci_ev_enrypt_chg *ev);
void ble_br_hs_rx_num_completed_pkts(uint16_t handle, uint16_t num_pkts);
/* Sends what waited for room in the controller, on any connection */
void ble_br_hs_tx_wakeup(void);
/* Has the controller take no new connection and end the ones there are;
 * gives how many are ending
 */
int ble_br_hs_stop(void);
/* Time with no channel and no audio a connection is ended after, 0 for never */
void ble_br_hs_set_idle_timeout(uint32_t ms);
int ble_br_hs_rx_acl(uint16_t handle, uint8_t pb, struct os_mbuf *om);

/* A connection ended; the host may be waiting for it to stop (ble_hs_stop.c) */
void ble_hs_stop_br_disconnected(void);

int32_t ble_br_hs_timer(void);

/* A deadline some milliseconds from now, for the timer function of a module */
ble_npl_time_t ble_br_hs_deadline(uint32_t ms);
/* Whether a deadline has passed; if not, ticks takes the time left if sooner */
bool ble_br_hs_expired(ble_npl_time_t exp, ble_npl_time_t now, int32_t *ticks);

typedef int ble_br_hs_call_fn(void *arg);
int ble_br_hs_call(ble_br_hs_call_fn *fn, void *arg);

/* Connections (ble_br_hs.c) */

#define BLE_BR_CONN_F_INCOMING     0x01
#define BLE_BR_CONN_F_CONNECTED    0x02
/* The link key in use is in the store */
#define BLE_BR_CONN_F_KEY_STORED   0x04
#define BLE_BR_CONN_F_AUTH_PENDING 0x08
#define BLE_BR_CONN_F_TX_CONT      0x10
/* The peer asked to connect, and was let, while it was being paged */
#define BLE_BR_CONN_F_CROSSED 0x20
/* Nothing uses the connection: it ends at its deadline */
#define BLE_BR_CONN_F_IDLE 0x40

struct ble_br_conn {
    bool in_use;
    uint8_t flags;
    uint16_t handle;
    uint8_t addr[BLE_DEV_ADDR_LEN];

    /* Security of the link, in the terms of the LE ones: encrypted is only
     * set with a key of the size and of the kind the host takes
     */
    struct ble_gap_sec_state sec_state;
    /* Type of the link key in use, BLE_BR_CONN_KEY_TYPE_NONE with none */
    uint8_t key_type;
    /* What the peer asked of the pairing, of its I/O capability response */
    uint8_t peer_auth_req;

    /* Synchronous connection with the peer, BLE_HS_CONN_HANDLE_NONE if none */
    uint16_t sco_handle;
    /* By when something has to use the connection */
    ble_npl_time_t idle_exp;

    /* ACL packets the controller holds */
    uint16_t outstanding_pkts;
    STAILQ_HEAD(, os_mbuf_pkthdr) txq;

    /* L2CAP PDU being reassembled */
    struct os_mbuf *rx_om;
    uint16_t rx_len;

    uint8_t sig_ident;

#if MYNEWT_VAL(BLE_BREDR_L2CAP_ERTM)
    /* Extended features of the L2CAP of the peer, once it told them */
    uint32_t l2cap_feat;
    uint8_t l2cap_info_state;
    uint8_t l2cap_info_ident;
#endif
};

#define BLE_BR_CONN_KEY_TYPE_NONE 0xff

struct ble_br_conn *ble_br_conn_alloc(const uint8_t *addr);
void ble_br_conn_free(struct ble_br_conn *conn);
struct ble_br_conn *ble_br_conn_find(uint16_t handle);
struct ble_br_conn *ble_br_conn_find_by_addr(const uint8_t *addr);

/* Queues an L2CAP PDU, which is consumed in any case */
int ble_br_hs_acl_tx(struct ble_br_conn *conn, struct os_mbuf *om);

int ble_br_hs_cmd(uint8_t ogf, uint16_t ocf, const void *cmd, uint8_t cmd_len,
                  void *rsp, uint8_t rsp_len);

/* GAP (ble_br_gap.c) */

void ble_br_gap_init(void);
int ble_br_gap_startup(void);
void ble_br_gap_reset(void);
int ble_br_gap_rx_evt(uint8_t code, const void *data, unsigned int len);
void ble_br_gap_rx_disconn_cmp(struct ble_br_conn *conn, uint8_t reason);
/* Tells of a connection that did not come up, and frees it */
void ble_br_gap_conn_failed(struct ble_br_conn *conn, int status);
int ble_br_gap_terminate_conn(struct ble_br_conn *conn, uint8_t hci_reason);
/* Turns the scans off in the controller; the setting is kept */
int ble_br_gap_stop(void);
void ble_br_gap_rx_enc_change(struct ble_br_conn *conn, uint8_t status, uint8_t mode);
int ble_br_gap_security_initiate_conn(struct ble_br_conn *conn);
uint64_t ble_br_gap_local_features(void);

/* Takes the link key derived from the LTK of an LE pairing with the peer,
 * unless it would take the place of a better one
 */
int ble_br_gap_derived_link_key(const uint8_t *addr, const uint8_t *key,
                                bool authenticated);

/* Adds a 16-bit service class to the extended inquiry response */
int ble_br_gap_eir_add_uuid16(uint16_t uuid16);

/* L2CAP (ble_br_l2cap.c) */

#define BLE_BR_L2CAP_PSM_SDP    0x0001
#define BLE_BR_L2CAP_PSM_RFCOMM 0x0003

/*
 * Modes an owner asks for its channel. Enhanced retransmission falls back
 * to basic mode with a peer that only does that, unless it is mandatory.
 */
#define BLE_BR_L2CAP_MODE_BASIC          0
#define BLE_BR_L2CAP_MODE_ERTM           1
#define BLE_BR_L2CAP_MODE_ERTM_MANDATORY 2
#define BLE_BR_L2CAP_MODE_MASK           0x03
/* Proposes frames with no FCS, which takes the peer to propose it too */
#define BLE_BR_L2CAP_MODE_F_NO_FCS 0x80

struct ble_br_l2cap_chan;

struct ble_br_l2cap_chan_ops {
    /* The channel is open, or failed to open and is gone */
    void (*connected)(struct ble_br_l2cap_chan *chan, int status, void *arg);
    void (*disconnected)(struct ble_br_l2cap_chan *chan, void *arg);
    /* The SDU is only valid during the call */
    void (*recv)(struct ble_br_l2cap_chan *chan, struct os_mbuf *om, void *arg);
};

#define BLE_BR_L2CAP_SERVER_F_ENCRYPT 0x01

struct ble_br_l2cap_server {
    SLIST_ENTRY(ble_br_l2cap_server) next;
    uint16_t psm;
    uint8_t flags;
    /* A BLE_BR_L2CAP_MODE, with its options */
    uint8_t mode;
    /* Accepts the channel by giving its callbacks */
    int (*accept)(uint16_t conn_handle,
                  const struct ble_br_l2cap_chan_ops **ops, void **arg);
};

void ble_br_l2cap_init(void);
int ble_br_l2cap_server_register(struct ble_br_l2cap_server *server);
/* mode is a BLE_BR_L2CAP_MODE, with its options */
int ble_br_l2cap_connect(uint16_t conn_handle, uint16_t psm, uint8_t mode,
                         const struct ble_br_l2cap_chan_ops *ops, void *arg,
                         struct ble_br_l2cap_chan **out_chan);
int ble_br_l2cap_disconnect(struct ble_br_l2cap_chan *chan);
/* Sends an SDU, which is consumed in any case */
int ble_br_l2cap_send(struct ble_br_l2cap_chan *chan, struct os_mbuf *om);
uint16_t ble_br_l2cap_chan_conn_handle(const struct ble_br_l2cap_chan *chan);
uint16_t ble_br_l2cap_chan_peer_mtu(const struct ble_br_l2cap_chan *chan);
/* The mode the channel is in: basic or enhanced retransmission */
uint8_t ble_br_l2cap_chan_mode(const struct ble_br_l2cap_chan *chan);
struct os_mbuf *ble_br_l2cap_alloc(void);
void ble_br_l2cap_rx(struct ble_br_conn *conn, uint8_t pb, struct os_mbuf *om);
void ble_br_l2cap_conn_broken(struct ble_br_conn *conn);
void ble_br_l2cap_enc_change(struct ble_br_conn *conn);
void ble_br_l2cap_timer(ble_npl_time_t now, int32_t *ticks);
/* Whether the connection has a channel, open or on its way */
bool ble_br_l2cap_conn_has_chans(const struct ble_br_conn *conn);

/* SDP (ble_br_sdp.c) */

struct ble_br_sdp_attr {
    uint16_t id;
    /* The value, as a data element */
    const uint8_t *value;
    uint8_t value_len;
};

struct ble_br_sdp_record {
    const struct ble_br_sdp_attr *attrs;
    uint8_t num_attrs;
    /* UUIDs a search matches the record with */
    const uint16_t *uuids;
    uint8_t num_uuids;
};

/* channel is 0 if the peer has no such service */
typedef void ble_br_sdp_rfcomm_fn(uint16_t conn_handle, int status,
                                  uint8_t channel, void *arg);

/* What the record of a service tells of it */
struct ble_br_sdp_service {
    /* RFCOMM server channel, 0 if it has none */
    uint8_t rfcomm_channel;
    /* L2CAP PSM of an OBEX service, 0 if it has none */
    uint16_t goep_l2cap_psm;
    /* Version in the first profile descriptor, 0 if it has none */
    uint16_t profile_version;
    /* Features of a Phone Book Access server, if it tells them */
    bool has_pbap_features;
    uint32_t pbap_features;
};

/* service is NULL unless status is 0; it is only valid during the call */
typedef void ble_br_sdp_service_fn(uint16_t conn_handle, int status,
                                   const struct ble_br_sdp_service *service,
                                   void *arg);

void ble_br_sdp_init(void);
void ble_br_sdp_timer(ble_npl_time_t now, int32_t *ticks);
void ble_br_sdp_conn_broken(uint16_t conn_handle);
int ble_br_sdp_register(const struct ble_br_sdp_record *record);
/*
 * Searches wait for the ones asked for before them: BLE_HS_EBUSY if there
 * are BLE_BREDR_SDP_MAX_SEARCHES already.
 */
int ble_br_sdp_find_rfcomm(uint16_t conn_handle, uint16_t uuid16,
                           ble_br_sdp_rfcomm_fn *cb, void *cb_arg);
/* Like ble_br_sdp_find_rfcomm(), with all that is known of the service */
int ble_br_sdp_find_service(uint16_t conn_handle, uint16_t uuid16,
                            ble_br_sdp_service_fn *cb, void *cb_arg);

/* RFCOMM (ble_br_rfcomm.c) */

struct ble_br_rfcomm_dlc;

struct ble_br_rfcomm_dlc_ops {
    /* The link is open, or failed to open and is gone */
    void (*connected)(struct ble_br_rfcomm_dlc *dlc, int status, void *arg);
    void (*disconnected)(struct ble_br_rfcomm_dlc *dlc, void *arg);
    void (*recv)(struct ble_br_rfcomm_dlc *dlc, const uint8_t *data,
                 uint16_t len, void *arg);
    /* A frame that waited, for a credit or for a buffer, went out; optional */
    void (*sent)(struct ble_br_rfcomm_dlc *dlc, void *arg);
};

struct ble_br_rfcomm_server {
    SLIST_ENTRY(ble_br_rfcomm_server) next;
    uint8_t channel;
    /* Accepts the link by giving its callbacks; the link is the one they
     * are called with, and can be closed from then on
     */
    int (*accept)(uint16_t conn_handle, struct ble_br_rfcomm_dlc *dlc,
                  const struct ble_br_rfcomm_dlc_ops **ops, void **arg);
};

void ble_br_rfcomm_init(void);
void ble_br_rfcomm_timer(ble_npl_time_t now, int32_t *ticks);
int ble_br_rfcomm_server_register(struct ble_br_rfcomm_server *server);
int ble_br_rfcomm_connect(uint16_t conn_handle, uint8_t channel,
                          const struct ble_br_rfcomm_dlc_ops *ops, void *arg,
                          struct ble_br_rfcomm_dlc **out_dlc);
int ble_br_rfcomm_disconnect(struct ble_br_rfcomm_dlc *dlc);
/*
 * Takes a frame, which waits if it cannot go yet: BLE_HS_EBUSY until it
 * went. A frame that waited and is then lost takes the link with it.
 */
int ble_br_rfcomm_send(struct ble_br_rfcomm_dlc *dlc, const uint8_t *data,
                       uint16_t len);
uint16_t ble_br_rfcomm_dlc_conn_handle(const struct ble_br_rfcomm_dlc *dlc);
/* The largest payload ble_br_rfcomm_send() takes */
uint16_t ble_br_rfcomm_dlc_mtu(const struct ble_br_rfcomm_dlc *dlc);

/* Synchronous connections (ble_br_sco.c) */

struct ble_br_sco_params {
    uint16_t voice_setting;
    uint16_t max_latency;
    uint8_t retrans_effort;
    uint16_t pkt_type;
};

/* What the controller tells of the connection that is up */
struct ble_br_sco_info {
    uint8_t air_mode;
    uint16_t rx_pkt_len;
    uint16_t tx_pkt_len;
};

struct ble_br_sco_ops {
    /* Whether to accept a connection, and how */
    int (*accept)(const uint8_t *addr, uint8_t link_type,
                  struct ble_br_sco_params *params);
    void (*connected)(const uint8_t *addr, int status, uint16_t sco_handle);
    void (*disconnected)(uint16_t sco_handle, int reason);
    /* The controller changed the connection: see ble_br_sco_get_info() */
    void (*changed)(uint16_t sco_handle);
};

void ble_br_sco_reset(void);
void ble_br_sco_set_ops(const struct ble_br_sco_ops *ops);
int ble_br_sco_connect(uint16_t conn_handle, const struct ble_br_sco_params *params);
int ble_br_sco_disconnect(uint16_t sco_handle);
/*
 * Ends a connection its owner forgets from now: tried again for as long as
 * the controller refuses, and nothing is told once it is done
 */
void ble_br_sco_release(uint16_t sco_handle);
int ble_br_sco_get_info(uint16_t sco_handle, struct ble_br_sco_info *info);
/* Whether a connection with the peer is being set up */
bool ble_br_sco_is_pending(const uint8_t *addr);
void ble_br_sco_timer(ble_npl_time_t now, int32_t *ticks);
void ble_br_sco_rx_conn_request(const struct ble_hci_ev_conn_request *ev);
int ble_br_sco_rx_evt(uint8_t code, const void *data, unsigned int len);
int ble_br_sco_rx_disconn_cmp(uint16_t handle, uint8_t reason);
void ble_br_sco_conn_broken(const uint8_t *addr);

/* Hands-Free (ble_br_hfp_hf.c) */

void ble_br_hfp_hf_reset(void);
void ble_br_hfp_hf_conn_broken(uint16_t conn_handle);
void ble_br_hfp_hf_enc_change(uint16_t conn_handle, int status);
void ble_br_hfp_hf_timer(ble_npl_time_t now, int32_t *ticks);

/* OBEX (ble_br_obex.c) */

/* Requests, with the final bit */
#define BLE_BR_OBEX_OP_CONNECT    0x80
#define BLE_BR_OBEX_OP_DISCONNECT 0x81
#define BLE_BR_OBEX_OP_GET        0x83
#define BLE_BR_OBEX_OP_SETPATH    0x85
#define BLE_BR_OBEX_OP_ABORT      0xff

/* Response codes, with the final bit */
#define BLE_BR_OBEX_RSP_CONTINUE        0x90
#define BLE_BR_OBEX_RSP_SUCCESS         0xa0
#define BLE_BR_OBEX_RSP_BAD_REQUEST     0xc0
#define BLE_BR_OBEX_RSP_UNAUTHORIZED    0xc1
#define BLE_BR_OBEX_RSP_FORBIDDEN       0xc3
#define BLE_BR_OBEX_RSP_NOT_FOUND       0xc4
#define BLE_BR_OBEX_RSP_NOT_IMPLEMENTED 0xd1
#define BLE_BR_OBEX_RSP_UNAVAILABLE     0xd3

/* Headers; the upper two bits tell how the value is encoded */
#define BLE_BR_OBEX_HDR_NAME        0x01
#define BLE_BR_OBEX_HDR_TYPE        0x42
#define BLE_BR_OBEX_HDR_TARGET      0x46
#define BLE_BR_OBEX_HDR_BODY        0x48
#define BLE_BR_OBEX_HDR_END_OF_BODY 0x49
#define BLE_BR_OBEX_HDR_WHO         0x4a
#define BLE_BR_OBEX_HDR_APP_PARAMS  0x4c
#define BLE_BR_OBEX_HDR_SRM         0x97
#define BLE_BR_OBEX_HDR_SRMP        0x98
#define BLE_BR_OBEX_HDR_LENGTH      0xc3
#define BLE_BR_OBEX_HDR_CONN_ID     0xcb

/* What a session goes over */
#define BLE_BR_OBEX_TRANSPORT_RFCOMM 0
#define BLE_BR_OBEX_TRANSPORT_L2CAP  1

/* Flags of SETPATH: go up a level first, do not create the folder */
#define BLE_BR_OBEX_SETPATH_F_UP        0x01
#define BLE_BR_OBEX_SETPATH_F_NO_CREATE 0x02

struct ble_br_obex;

struct ble_br_obex_ops {
    /* The session is up, or failed to come up and is gone */
    void (*connected)(struct ble_br_obex *obex, int status, void *arg);
    /* The session is gone, other than by ble_br_obex_close() */
    void (*disconnected)(struct ble_br_obex *obex, int status, void *arg);
    /*
     * A response to GET or SETPATH. After Continue the next part of the
     * object is asked for, unless the server sends it on its own. The
     * headers are only valid during the call.
     */
    void (*response)(struct ble_br_obex *obex, uint8_t code,
                     const uint8_t *hdrs, uint16_t hdrs_len, void *arg);
};

/*
 * A client session, kept by the profile that uses it. It goes over an
 * RFCOMM link or over an L2CAP channel in enhanced retransmission mode,
 * where GET is in single response mode if the server agrees.
 */
struct ble_br_obex {
    const struct ble_br_obex_ops *ops;
    void *arg;
    struct ble_br_rfcomm_dlc *dlc;
#if MYNEWT_VAL(BLE_BREDR_L2CAP_ERTM)
    struct ble_br_l2cap_chan *chan;
#endif
    uint8_t transport;
    uint8_t state;
    /* The request that waits for its response, 0 if none */
    uint8_t op;
    bool abort;
    /* How far the single response mode of the GET in course got */
    uint8_t srm;
    /* What the server answered to CONNECT, 0 if it did not */
    uint8_t connect_code;
    /* The link could not be opened, or is of no use */
    bool open_failed;
    /* The owner asks for each next part of the object of a GET */
    bool manual;
    /* The owner has a part of the object and did not ask for the next yet */
    bool held;
    /* Responses to the GET in course in a row with nothing of the object */
    uint8_t empty_cnt;
    /* Why the session ends as soon as the timer runs, 0 if it does not */
    int err;
    bool has_conn_id;
    uint32_t conn_id;
    uint16_t peer_max_pkt_len;
    ble_npl_time_t exp;
    const uint8_t *target;
    uint8_t target_len;
    const uint8_t *app_params;
    uint8_t app_params_len;

    /* The request, sent a frame at a time */
    uint8_t tx_buf[MYNEWT_VAL(BLE_BREDR_OBEX_MAX_PKT_LEN)];
    uint16_t tx_len;
    uint16_t tx_off;

    /* The response being reassembled */
    uint8_t rx_buf[MYNEWT_VAL(BLE_BREDR_OBEX_MAX_PKT_LEN)];
    uint16_t rx_len;
};

/* Room for the headers of a request */
struct ble_br_obex_buf {
    uint8_t *data;
    uint16_t size;
    uint16_t len;
};

struct ble_br_obex_hdr {
    uint8_t id;
    /* The value of a byte sequence or of unicode text, in UTF-16BE */
    const uint8_t *data;
    uint16_t len;
    /* The value of a one or four byte quantity */
    uint32_t val;
};

void ble_br_obex_init(struct ble_br_obex *obex,
                      const struct ble_br_obex_ops *ops, void *arg);
/* Application parameters for CONNECT; they have to stay valid meanwhile */
void ble_br_obex_set_app_params(struct ble_br_obex *obex,
                                const uint8_t *params, uint8_t len);
/*
 * Opens the link, over RFCOMM or over L2CAP, and the session; target has to
 * stay valid meanwhile
 */
int ble_br_obex_connect(struct ble_br_obex *obex, uint16_t conn_handle,
                        uint8_t channel, const uint8_t *target, uint8_t target_len);
int ble_br_obex_connect_l2cap(struct ble_br_obex *obex, uint16_t conn_handle,
                              uint16_t psm, const uint8_t *target,
                              uint8_t target_len);
/* Ends the session in order: the owner is told when it is gone */
int ble_br_obex_disconnect(struct ble_br_obex *obex);
/* Drops the session and the link at once; the owner is not told */
void ble_br_obex_close(struct ble_br_obex *obex);
/*
 * Starts a GET or SETPATH request: the headers go in buf, which
 * ble_br_obex_req_send() then takes. flags is for SETPATH only.
 */
int ble_br_obex_req_begin(struct ble_br_obex *obex, uint8_t opcode,
                          uint8_t flags, struct ble_br_obex_buf *buf);
int ble_br_obex_req_send(struct ble_br_obex *obex, const struct ble_br_obex_buf *buf);
/* Stops the GET in course: its last response is the one to ABORT */
int ble_br_obex_abort(struct ble_br_obex *obex);
/*
 * Whether the owner asks for each next part of the object of a GET with
 * ble_br_obex_next(), rather than the session as soon as it has one. The
 * session has no time limit while it waits for the owner. Not to be changed
 * while a GET is in course.
 */
void ble_br_obex_set_flow_control(struct ble_br_obex *obex, bool manual);
/* Asks for the next part of the object, after a response that is not the last */
int ble_br_obex_next(struct ble_br_obex *obex);
void ble_br_obex_timer(struct ble_br_obex *obex, ble_npl_time_t now, int32_t *ticks);
/* The host error code a response code stands for */
int ble_br_obex_rsp_status(uint8_t code);

int ble_br_obex_put_bytes(struct ble_br_obex_buf *buf, uint8_t id,
                          const void *data, uint16_t len);
int ble_br_obex_put_u32(struct ble_br_obex_buf *buf, uint8_t id, uint32_t val);
/* Takes UTF-8; no text gives the empty header */
int ble_br_obex_put_unicode(struct ble_br_obex_buf *buf, uint8_t id,
                            const char *str, uint16_t len);
/*
 * Takes the next header off data: BLE_HS_EDONE when none is left,
 * BLE_HS_EBADDATA if it does not fit in what is left.
 */
int ble_br_obex_hdr_next(const uint8_t **data, uint16_t *len,
                         struct ble_br_obex_hdr *hdr);

/* Phone Book Access (ble_br_pbap_pce.c) */

void ble_br_pbap_pce_reset(void);
void ble_br_pbap_pce_conn_broken(uint16_t conn_handle);
void ble_br_pbap_pce_enc_change(uint16_t conn_handle, int status);
void ble_br_pbap_pce_timer(ble_npl_time_t now, int32_t *ticks);

#ifdef __cplusplus
}
#endif

#endif
