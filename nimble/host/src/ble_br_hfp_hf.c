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

#if MYNEWT_VAL(BLE_BREDR_HFP_HF)

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "os/os.h"
#include "host/ble_hs_log.h"
#include "host/ble_br_hfp_hf.h"
#include "ble_hs_priv.h"
#include "ble_br_priv.h"
#include "ble_br_sdp_priv.h"

#define BLE_BR_HFP_HF_CHANNEL MYNEWT_VAL(BLE_BREDR_HFP_HF_RFCOMM_CHANNEL)

/* Version 1.7 of the profile */
#define BLE_BR_HFP_VERSION 0x0107

/* Features given in the service record */
#define BLE_BR_HFP_HF_SDP_FEAT_ECNR   0x0001
#define BLE_BR_HFP_HF_SDP_FEAT_CLI    0x0004
#define BLE_BR_HFP_HF_SDP_FEAT_VOLUME 0x0010
#define BLE_BR_HFP_HF_SDP_FEAT_WBS    0x0020
#if MYNEWT_VAL(BLE_BREDR_HFP_HF_ECNR)
#define BLE_BR_HFP_HF_SDP_FEATURES_ECNR BLE_BR_HFP_HF_SDP_FEAT_ECNR
#else
#define BLE_BR_HFP_HF_SDP_FEATURES_ECNR 0
#endif
#if MYNEWT_VAL(BLE_BREDR_HFP_HF_WBS)
#define BLE_BR_HFP_HF_SDP_FEATURES                                            \
    (BLE_BR_HFP_HF_SDP_FEAT_CLI | BLE_BR_HFP_HF_SDP_FEAT_VOLUME |             \
     BLE_BR_HFP_HF_SDP_FEAT_WBS | BLE_BR_HFP_HF_SDP_FEATURES_ECNR)
#else
#define BLE_BR_HFP_HF_SDP_FEATURES                                            \
    (BLE_BR_HFP_HF_SDP_FEAT_CLI | BLE_BR_HFP_HF_SDP_FEAT_VOLUME |             \
     BLE_BR_HFP_HF_SDP_FEATURES_ECNR)
#endif

/* Features exchanged with AT+BRSF */
#define BLE_BR_HFP_HF_FEAT_ECNR      0x0001
#define BLE_BR_HFP_HF_FEAT_CLI     0x0004
#define BLE_BR_HFP_HF_FEAT_VOLUME  0x0010
#define BLE_BR_HFP_HF_FEAT_CODEC_NEG 0x0080
#define BLE_BR_HFP_HF_FEAT_ESCO_S4 0x0200
#define BLE_BR_HFP_AG_FEAT_ECNR      0x0002
#define BLE_BR_HFP_AG_FEAT_INBAND    0x0008
#define BLE_BR_HFP_AG_FEAT_EXT_ERR   0x0100
#define BLE_BR_HFP_AG_FEAT_CODEC_NEG 0x0200
#define BLE_BR_HFP_AG_FEAT_ESCO_S4 0x0800

/* The codecs the device has, as given to the audio gateway */
#define BLE_BR_HFP_HF_CMD_BAC_CVSD "AT+BAC=1\r"
#define BLE_BR_HFP_HF_CMD_BAC_MSBC "AT+BAC=1,2\r"

/*
 * Packet types of a synchronous connection. The basic rate ones are named
 * to be used, the enhanced data rate ones not to be.
 */
#define BLE_BR_HFP_PKT_NO_EDR_BUT_2EV3                                        \
    (BLE_HCI_SYNCH_PKT_NO_3EV3 | BLE_HCI_SYNCH_PKT_NO_2EV5 | BLE_HCI_SYNCH_PKT_NO_3EV5)
#define BLE_BR_HFP_PKT_NO_EDR                                                 \
    (BLE_HCI_SYNCH_PKT_NO_2EV3 | BLE_BR_HFP_PKT_NO_EDR_BUT_2EV3)
#define BLE_BR_HFP_PKT_2EV3 BLE_BR_HFP_PKT_NO_EDR_BUT_2EV3
#define BLE_BR_HFP_PKT_EV3  (BLE_HCI_SYNCH_PKT_EV3 | BLE_BR_HFP_PKT_NO_EDR)
#define BLE_BR_HFP_PKT_HV3  (BLE_HCI_SYNCH_PKT_HV3 | BLE_BR_HFP_PKT_NO_EDR)
#define BLE_BR_HFP_PKT_HV1  (BLE_HCI_SYNCH_PKT_HV1 | BLE_BR_HFP_PKT_NO_EDR)

/* What the controller needs for a setting of the audio connection */
#define BLE_BR_HFP_SETTING_NEED_EDR    0
#define BLE_BR_HFP_SETTING_NEED_EDR_S4 1
#define BLE_BR_HFP_SETTING_NEED_ESCO   2
#define BLE_BR_HFP_SETTING_NEED_HV3    3
#define BLE_BR_HFP_SETTING_NEED_SCO    4

/* How long the audio gateway takes to answer a command at most */
#define BLE_BR_HFP_HF_CMD_TIMEOUT 10000

/*
 * How much longer the answer of a command that timed out is waited for:
 * the next command is not sent meanwhile, as it would take that answer.
 * Short, as the commands that wait may be ones the audio gateway times.
 */
#define BLE_BR_HFP_HF_CMD_LATE_TIMEOUT 2000

/* How long the audio gateway takes to set up the audio it agreed to */
#define BLE_BR_HFP_HF_AUDIO_TIMEOUT 10000

#define BLE_BR_HFP_HF_LINE_MAX_LEN   255
#define BLE_BR_HFP_HF_CMD_MAX_LEN    (BLE_BR_HFP_HF_AT_MAX_LEN + 1)
#define BLE_BR_HFP_HF_CMD_QUEUE_LEN  4
#define BLE_BR_HFP_HF_MAX_INDICATORS 20

#define BLE_BR_HFP_HF_STATE_IDLE        0
#define BLE_BR_HFP_HF_STATE_SECURING    1
#define BLE_BR_HFP_HF_STATE_DISCOVERING 2
#define BLE_BR_HFP_HF_STATE_CONNECTING  3
#define BLE_BR_HFP_HF_STATE_SLC         4
#define BLE_BR_HFP_HF_STATE_CONNECTED   5
/* Being closed: the application is told */
#define BLE_BR_HFP_HF_STATE_CLOSING     6

/* Commands of the service level connection setup, in order */
#define BLE_BR_HFP_HF_SLC_BRSF      0
#define BLE_BR_HFP_HF_SLC_BAC       1
#define BLE_BR_HFP_HF_SLC_CIND_TEST 2
#define BLE_BR_HFP_HF_SLC_CIND_READ 3
#define BLE_BR_HFP_HF_SLC_CMER      4
#define BLE_BR_HFP_HF_SLC_DONE      5

/*
 * Who waits for the result of a command: the application, for the commands
 * of enum ble_br_hfp_hf_cmd, or the host itself
 */
#define BLE_BR_HFP_HF_CMD_INTERNAL 0x80
#define BLE_BR_HFP_HF_CMD_BCC      0x81

/* Commands the host sends by itself once the connection is up, in order */
#define BLE_BR_HFP_HF_AUTO_BCS  0x01
#define BLE_BR_HFP_HF_AUTO_CLIP 0x02
#define BLE_BR_HFP_HF_AUTO_CMEE 0x04
#define BLE_BR_HFP_HF_AUTO_VGS  0x08
#define BLE_BR_HFP_HF_AUTO_VGM  0x10

/*
 * Settings of an audio connection with CVSD the host sets up, from the one
 * the profile prefers down: S4, S3, S2, S1, D1 and D0
 */
static const struct {
    uint16_t max_latency;
    uint8_t retrans_effort;
    uint16_t pkt_type;
    uint8_t need;
} ble_br_hfp_hf_settings[] = {
    {
     .max_latency = 12,
     .retrans_effort = BLE_HCI_SYNCH_RETRANS_QUALITY,
     .pkt_type = BLE_BR_HFP_PKT_2EV3,
     .need = BLE_BR_HFP_SETTING_NEED_EDR_S4,
     },
    {
     .max_latency = 10,
     .retrans_effort = BLE_HCI_SYNCH_RETRANS_POWER,
     .pkt_type = BLE_BR_HFP_PKT_2EV3,
     .need = BLE_BR_HFP_SETTING_NEED_EDR,
     },
    {
     .max_latency = 7,
     .retrans_effort = BLE_HCI_SYNCH_RETRANS_POWER,
     .pkt_type = BLE_BR_HFP_PKT_2EV3,
     .need = BLE_BR_HFP_SETTING_NEED_EDR,
     },
    {
     .max_latency = 7,
     .retrans_effort = BLE_HCI_SYNCH_RETRANS_POWER,
     .pkt_type = BLE_BR_HFP_PKT_EV3,
     .need = BLE_BR_HFP_SETTING_NEED_ESCO,
     },
    {
     .max_latency = BLE_HCI_SYNCH_LATENCY_DONT_CARE,
     .retrans_effort = BLE_HCI_SYNCH_RETRANS_DONT_CARE,
     .pkt_type = BLE_BR_HFP_PKT_HV3,
     .need = BLE_BR_HFP_SETTING_NEED_HV3,
     },
    {
     .max_latency = BLE_HCI_SYNCH_LATENCY_DONT_CARE,
     .retrans_effort = BLE_HCI_SYNCH_RETRANS_DONT_CARE,
     .pkt_type = BLE_BR_HFP_PKT_HV1,
     .need = BLE_BR_HFP_SETTING_NEED_SCO,
     },
};

#define BLE_BR_HFP_HF_NUM_SETTINGS                                            \
    (sizeof(ble_br_hfp_hf_settings) / sizeof(ble_br_hfp_hf_settings[0]))

static const uint8_t ble_br_hfp_hf_sdp_classes[] = {
    BLE_BR_SDP_DE_SEQ8,   6,
    BLE_BR_SDP_DE_UUID16, BLE_BR_SDP_BE16(BLE_BR_SDP_UUID_HANDSFREE),
    BLE_BR_SDP_DE_UUID16, BLE_BR_SDP_BE16(BLE_BR_SDP_UUID_GENERIC_AUDIO),
};

static const uint8_t ble_br_hfp_hf_sdp_protocols[] = {
    BLE_BR_SDP_DE_SEQ8,   12,
    BLE_BR_SDP_DE_SEQ8,   3,
    BLE_BR_SDP_DE_UUID16, BLE_BR_SDP_BE16(BLE_BR_SDP_UUID_L2CAP),
    BLE_BR_SDP_DE_SEQ8,   5,
    BLE_BR_SDP_DE_UUID16, BLE_BR_SDP_BE16(BLE_BR_SDP_UUID_RFCOMM),
    BLE_BR_SDP_DE_UINT8,  BLE_BR_HFP_HF_CHANNEL,
};

static const uint8_t ble_br_hfp_hf_sdp_browse[] = {
    BLE_BR_SDP_DE_SEQ8,
    3,
    BLE_BR_SDP_DE_UUID16,
    BLE_BR_SDP_BE16(BLE_BR_SDP_UUID_PUBLIC_BROWSE_ROOT),
};

static const uint8_t ble_br_hfp_hf_sdp_profiles[] = {
    BLE_BR_SDP_DE_SEQ8,   8,
    BLE_BR_SDP_DE_SEQ8,   6,
    BLE_BR_SDP_DE_UUID16, BLE_BR_SDP_BE16(BLE_BR_SDP_UUID_HANDSFREE),
    BLE_BR_SDP_DE_UINT16, BLE_BR_SDP_BE16(BLE_BR_HFP_VERSION),
};

static const uint8_t ble_br_hfp_hf_sdp_name[] = {
    BLE_BR_SDP_DE_TEXT8, 10, 'H', 'a', 'n', 'd', 's', '-', 'F', 'r', 'e', 'e',
};

static const uint8_t ble_br_hfp_hf_sdp_features[] = {
    BLE_BR_SDP_DE_UINT16,
    BLE_BR_SDP_BE16(BLE_BR_HFP_HF_SDP_FEATURES),
};

static const struct ble_br_sdp_attr ble_br_hfp_hf_sdp_attrs[] = {
    { BLE_BR_SDP_ATTR_SERVICE_CLASS_LIST, ble_br_hfp_hf_sdp_classes,
     sizeof(ble_br_hfp_hf_sdp_classes)   },
    { BLE_BR_SDP_ATTR_PROTOCOL_DESC_LIST, ble_br_hfp_hf_sdp_protocols,
     sizeof(ble_br_hfp_hf_sdp_protocols) },
    { BLE_BR_SDP_ATTR_BROWSE_GROUP_LIST,  ble_br_hfp_hf_sdp_browse,
     sizeof(ble_br_hfp_hf_sdp_browse)    },
    { BLE_BR_SDP_ATTR_PROFILE_DESC_LIST,  ble_br_hfp_hf_sdp_profiles,
     sizeof(ble_br_hfp_hf_sdp_profiles)  },
    { BLE_BR_SDP_ATTR_SERVICE_NAME,       ble_br_hfp_hf_sdp_name,
     sizeof(ble_br_hfp_hf_sdp_name)      },
    { BLE_BR_SDP_ATTR_SUPPORTED_FEATURES, ble_br_hfp_hf_sdp_features,
     sizeof(ble_br_hfp_hf_sdp_features)  },
};

static const uint16_t ble_br_hfp_hf_sdp_uuids[] = {
    BLE_BR_SDP_UUID_HANDSFREE,
    BLE_BR_SDP_UUID_GENERIC_AUDIO,
    BLE_BR_SDP_UUID_L2CAP,
    BLE_BR_SDP_UUID_RFCOMM,
    BLE_BR_SDP_UUID_PUBLIC_BROWSE_ROOT,
};

static const struct ble_br_sdp_record ble_br_hfp_hf_sdp_record = {
    .attrs = ble_br_hfp_hf_sdp_attrs,
    .num_attrs = sizeof(ble_br_hfp_hf_sdp_attrs) / sizeof(ble_br_hfp_hf_sdp_attrs[0]),
    .uuids = ble_br_hfp_hf_sdp_uuids,
    .num_uuids = sizeof(ble_br_hfp_hf_sdp_uuids) / sizeof(ble_br_hfp_hf_sdp_uuids[0]),
};

static const char *const ble_br_hfp_hf_ind_names[BLE_BR_HFP_HF_IND_COUNT] = {
    [BLE_BR_HFP_HF_IND_SERVICE] = "service",
    [BLE_BR_HFP_HF_IND_CALL] = "call",
    [BLE_BR_HFP_HF_IND_CALLSETUP] = "callsetup",
    [BLE_BR_HFP_HF_IND_CALLHELD] = "callheld",
    [BLE_BR_HFP_HF_IND_SIGNAL] = "signal",
    [BLE_BR_HFP_HF_IND_ROAM] = "roam",
    [BLE_BR_HFP_HF_IND_BATTCHG] = "battchg",
};

/* The connection with one audio gateway */
struct ble_br_hfp_hf {
    uint8_t state;
    uint16_t conn_handle;
    struct ble_br_rfcomm_dlc *dlc;
    uint16_t sco_handle;

    uint8_t slc_step;
    uint32_t ag_features;
    /* Codec of the next audio connection, as the audio gateway selects it */
    uint8_t codec;
    /* The codec the audio gateway selected, until it is answered */
    uint8_t bcs_id;
    /* Whether the audio gateway sends its ring tone over the audio */
    bool inband_ring;
    /* Indicator of each position the audio gateway reports, plus one */
    uint8_t ind_map[BLE_BR_HFP_HF_MAX_INDICATORS];
    /*
     * Values of the indicators that came before the application was told of
     * the connection, and which ones: they are told right after it
     */
    uint8_t ind_val[BLE_BR_HFP_HF_IND_COUNT];
    uint8_t ind_held;

    /* One command at a time: the rest waits for its answer */
    bool cmd_pending;
    /* The command timed out: its answer may still come */
    bool cmd_late;
    ble_npl_time_t cmd_exp;
    uint8_t cmd_type;
    char cmd_queue[BLE_BR_HFP_HF_CMD_QUEUE_LEN][BLE_BR_HFP_HF_CMD_MAX_LEN + 1];
    uint8_t cmd_queue_type[BLE_BR_HFP_HF_CMD_QUEUE_LEN];
    uint8_t cmd_head;
    uint8_t cmd_count;
    /* Commands of the host that are to be sent, before the ones that wait */
    uint8_t auto_cmds;

    /* The audio gateway was asked for the audio, and then agreed to it */
    bool audio_req;
    bool audio_wait;
    ble_npl_time_t audio_exp;
    /* The host sets the audio connection up, with one of the settings */
    bool audio_setup;
    bool audio_cancel;
    uint8_t audio_setting;

    char line[BLE_BR_HFP_HF_LINE_MAX_LEN + 1];
    uint16_t line_len;
    /* The line is longer than what is kept of it */
    bool line_overflow;
};

static struct ble_br_hfp_hf ble_br_hfp_hf_conns[MYNEWT_VAL(BLE_BREDR_HFP_HF_MAX_CONNECTIONS)];

static ble_br_hfp_hf_event_fn *ble_br_hfp_hf_cb;
static void *ble_br_hfp_hf_cb_arg;

/*
 * Gains the application set last, negative if it set none: the ones of the
 * device, whichever audio gateway it is connected to
 */
static int8_t ble_br_hfp_hf_spk_gain = -1;
static int8_t ble_br_hfp_hf_mic_gain = -1;

static const struct ble_br_rfcomm_dlc_ops ble_br_hfp_hf_dlc_ops;

/* The connection with the audio gateway of an ACL connection, if any */
static struct ble_br_hfp_hf *
ble_br_hfp_hf_find(uint16_t conn_handle)
{
    struct ble_br_hfp_hf *hf;
    int i;

    for (i = 0; i < MYNEWT_VAL(BLE_BREDR_HFP_HF_MAX_CONNECTIONS); i++) {
        hf = &ble_br_hfp_hf_conns[i];
        if (hf->state != BLE_BR_HFP_HF_STATE_IDLE && hf->conn_handle == conn_handle) {
            return hf;
        }
    }

    return NULL;
}

static struct ble_br_hfp_hf *
ble_br_hfp_hf_find_by_addr(const uint8_t *addr)
{
    struct ble_br_hfp_hf *hf;
    struct ble_br_conn *conn;
    int i;

    for (i = 0; i < MYNEWT_VAL(BLE_BREDR_HFP_HF_MAX_CONNECTIONS); i++) {
        hf = &ble_br_hfp_hf_conns[i];
        if (hf->state == BLE_BR_HFP_HF_STATE_IDLE) {
            continue;
        }

        conn = ble_br_conn_find(hf->conn_handle);
        if (conn != NULL && memcmp(conn->addr, addr, BLE_DEV_ADDR_LEN) == 0) {
            return hf;
        }
    }

    return NULL;
}

/* Takes a connection that is free, in the state given */
static struct ble_br_hfp_hf *
ble_br_hfp_hf_alloc(uint16_t conn_handle, uint8_t state)
{
    struct ble_br_hfp_hf *hf;
    int i;

    for (i = 0; i < MYNEWT_VAL(BLE_BREDR_HFP_HF_MAX_CONNECTIONS); i++) {
        hf = &ble_br_hfp_hf_conns[i];
        if (hf->state == BLE_BR_HFP_HF_STATE_IDLE) {
            hf->state = state;
            hf->conn_handle = conn_handle;
            return hf;
        }
    }

    return NULL;
}

static void
ble_br_hfp_hf_event(struct ble_br_hfp_hf *hf, struct ble_br_hfp_hf_event *event)
{
    event->conn_handle = hf->conn_handle;
    ble_br_hfp_hf_cb(event, ble_br_hfp_hf_cb_arg);
}

/* Forgets the audio gateway and tells the application */
static void
ble_br_hfp_hf_close(struct ble_br_hfp_hf *hf, int status)
{
    struct ble_br_hfp_hf_event event;
    struct ble_br_rfcomm_dlc *dlc = hf->dlc;
    uint8_t state = hf->state;
    uint16_t conn_handle = hf->conn_handle;
    uint16_t sco_handle = hf->sco_handle;
    bool audio_pending = hf->audio_req || hf->audio_setup;

    if (state == BLE_BR_HFP_HF_STATE_IDLE || state == BLE_BR_HFP_HF_STATE_CLOSING) {
        return;
    }

    /* Gone for whatever the application does when told, yet not free to
     * be taken again before it is told all
     */
    hf->state = BLE_BR_HFP_HF_STATE_CLOSING;
    hf->dlc = NULL;
    hf->sco_handle = BLE_HS_CONN_HANDLE_NONE;
    hf->cmd_pending = false;
    hf->cmd_late = false;
    hf->cmd_count = 0;
    hf->auto_cmds = 0;
    hf->audio_req = false;
    hf->audio_wait = false;
    hf->audio_setup = false;
    hf->audio_cancel = false;
    hf->line_len = 0;
    hf->line_overflow = false;
    hf->codec = BLE_BR_HFP_HF_CODEC_CVSD;

    /* The audio goes with the service level connection */
    if (sco_handle != BLE_HS_CONN_HANDLE_NONE) {
        ble_br_sco_release(sco_handle);

        memset(&event, 0, sizeof(event));
        event.type = BLE_BR_HFP_HF_EVENT_AUDIO_DISCONNECT;
        event.conn_handle = conn_handle;
        event.audio_disconnect.sco_handle = sco_handle;
        ble_br_hfp_hf_cb(&event, ble_br_hfp_hf_cb_arg);
    } else if (state == BLE_BR_HFP_HF_STATE_CONNECTED && audio_pending) {
        /* So does the one the application waits for */
        memset(&event, 0, sizeof(event));
        event.type = BLE_BR_HFP_HF_EVENT_AUDIO_CONNECT;
        event.conn_handle = conn_handle;
        event.audio_connect.status = status;
        event.audio_connect.sco_handle = BLE_HS_CONN_HANDLE_NONE;
        ble_br_hfp_hf_cb(&event, ble_br_hfp_hf_cb_arg);
    }

    if (dlc != NULL) {
        ble_br_rfcomm_disconnect(dlc);
    }

    memset(&event, 0, sizeof(event));
    if (state == BLE_BR_HFP_HF_STATE_CONNECTED) {
        event.type = BLE_BR_HFP_HF_EVENT_DISCONNECT;
    } else {
        event.type = BLE_BR_HFP_HF_EVENT_CONNECT;
        event.connect.status = status;
    }
    event.conn_handle = conn_handle;

    hf->state = BLE_BR_HFP_HF_STATE_IDLE;
    hf->conn_handle = BLE_HS_CONN_HANDLE_NONE;

    ble_br_hfp_hf_cb(&event, ble_br_hfp_hf_cb_arg);
}

/*
 * Whether the device has mSBC: the controller is to carry it as it is, over
 * a link that retransmits
 */
static bool
ble_br_hfp_hf_has_msbc(void)
{
    uint64_t features;

    features = ble_br_gap_local_features();

    return (features & BLE_HCI_LMP_FEAT_ESCO_EV3) &&
           (features & BLE_HCI_LMP_FEAT_TRANSPARENT_SCO);
}

static const char *
ble_br_hfp_hf_cmd_bac(void)
{
    return ble_br_hfp_hf_has_msbc() ? BLE_BR_HFP_HF_CMD_BAC_MSBC :
                                      BLE_BR_HFP_HF_CMD_BAC_CVSD;
}

/* Whether the codec of the audio is negotiated with the audio gateway */
static bool
ble_br_hfp_hf_codec_neg(struct ble_br_hfp_hf *hf)
{
#if MYNEWT_VAL(BLE_BREDR_HFP_HF_WBS)
    return (hf->ag_features & BLE_BR_HFP_AG_FEAT_CODEC_NEG) != 0;
#else
    return false;
#endif
}

static int
ble_br_hfp_hf_cmd_tx(struct ble_br_hfp_hf *hf, const char *cmd, uint8_t type)
{
    int rc;

    if (hf->dlc == NULL) {
        return BLE_HS_ENOTCONN;
    }

    BLE_HS_LOG(DEBUG, "hfp tx: %s\n", cmd);

    rc = ble_br_rfcomm_send(hf->dlc, (const uint8_t *)cmd, strlen(cmd));
    if (rc == 0) {
        hf->cmd_pending = true;
        hf->cmd_exp = ble_br_hs_deadline(BLE_BR_HFP_HF_CMD_TIMEOUT);
        hf->cmd_type = type;
    }

    return rc;
}

/* Sends a command, once the ones before it are answered */
static int
ble_br_hfp_hf_cmd(struct ble_br_hfp_hf *hf, const char *cmd, uint8_t type)
{
    uint8_t idx;

    if (strlen(cmd) > BLE_BR_HFP_HF_CMD_MAX_LEN) {
        return BLE_HS_EINVAL;
    }

    if (!hf->cmd_pending) {
        return ble_br_hfp_hf_cmd_tx(hf, cmd, type);
    }

    if (hf->cmd_count == BLE_BR_HFP_HF_CMD_QUEUE_LEN) {
        return BLE_HS_EBUSY;
    }

    idx = (hf->cmd_head + hf->cmd_count) % BLE_BR_HFP_HF_CMD_QUEUE_LEN;
    strcpy(hf->cmd_queue[idx], cmd);
    hf->cmd_queue_type[idx] = type;
    hf->cmd_count++;

    return 0;
}

/* Tells who waits for the result of a command */
static void
ble_br_hfp_hf_cmd_done(struct ble_br_hfp_hf *hf, uint8_t type, int status, int cme_error)
{
    struct ble_br_hfp_hf_event event;

    memset(&event, 0, sizeof(event));

    if (type < BLE_BR_HFP_HF_CMD_INTERNAL) {
        event.type = BLE_BR_HFP_HF_EVENT_CMD_COMPLETE;
        event.cmd_complete.cmd = type;
        event.cmd_complete.status = status;
        if (cme_error >= 0) {
            event.cmd_complete.has_cme_error = true;
            event.cmd_complete.cme_error = cme_error;
        }
        ble_br_hfp_hf_event(hf, &event);
    } else if (type == BLE_BR_HFP_HF_CMD_BCC && status != 0) {
        /* The audio gateway does not set the audio connection up */
        hf->audio_req = false;
        hf->audio_cancel = false;
        event.type = BLE_BR_HFP_HF_EVENT_AUDIO_CONNECT;
        event.audio_connect.status = status;
        event.audio_connect.sco_handle = BLE_HS_CONN_HANDLE_NONE;
        ble_br_hfp_hf_event(hf, &event);
    } else if (type == BLE_BR_HFP_HF_CMD_BCC && hf->audio_req) {
        hf->audio_wait = true;
        hf->audio_exp = ble_br_hs_deadline(BLE_BR_HFP_HF_AUDIO_TIMEOUT);
    }
}

/* Takes the next command of the host itself, if one is to be sent */
static bool
ble_br_hfp_hf_cmd_auto(struct ble_br_hfp_hf *hf, char *cmd, size_t size)
{
    uint8_t cmds = hf->auto_cmds;

    if (cmds & BLE_BR_HFP_HF_AUTO_BCS) {
        hf->auto_cmds &= ~BLE_BR_HFP_HF_AUTO_BCS;
        if (hf->bcs_id == BLE_BR_HFP_HF_CODEC_CVSD ||
            hf->bcs_id == BLE_BR_HFP_HF_CODEC_MSBC) {
            snprintf(cmd, size, "AT+BCS=%u\r", hf->bcs_id);
        } else {
            /* Not one of ours: the audio gateway is told which ones are */
            snprintf(cmd, size, "%s", ble_br_hfp_hf_cmd_bac());
        }
    } else if (cmds & BLE_BR_HFP_HF_AUTO_CLIP) {
        /* Have the number of the caller sent with each ring */
        hf->auto_cmds &= ~BLE_BR_HFP_HF_AUTO_CLIP;
        snprintf(cmd, size, "AT+CLIP=1\r");
    } else if (cmds & BLE_BR_HFP_HF_AUTO_CMEE) {
        /* Have the reason of an error sent with it */
        hf->auto_cmds &= ~BLE_BR_HFP_HF_AUTO_CMEE;
        snprintf(cmd, size, "AT+CMEE=1\r");
    } else if (cmds & BLE_BR_HFP_HF_AUTO_VGS) {
        hf->auto_cmds &= ~BLE_BR_HFP_HF_AUTO_VGS;
        snprintf(cmd, size, "AT+VGS=%d\r", ble_br_hfp_hf_spk_gain);
    } else if (cmds & BLE_BR_HFP_HF_AUTO_VGM) {
        hf->auto_cmds &= ~BLE_BR_HFP_HF_AUTO_VGM;
        snprintf(cmd, size, "AT+VGM=%d\r", ble_br_hfp_hf_mic_gain);
    } else {
        return false;
    }

    return true;
}

/* Sends the next command, the ones of the host itself first */
static void
ble_br_hfp_hf_cmd_next(struct ble_br_hfp_hf *hf)
{
    char cmd[BLE_BR_HFP_HF_CMD_MAX_LEN + 1];
    uint8_t count = hf->cmd_count;
    uint8_t type;
    int rc;

    while (hf->state == BLE_BR_HFP_HF_STATE_CONNECTED && !hf->cmd_pending) {
        if (ble_br_hfp_hf_cmd_auto(hf, cmd, sizeof(cmd))) {
            type = BLE_BR_HFP_HF_CMD_INTERNAL;
        } else if (count > 0 && hf->cmd_count > 0) {
            strcpy(cmd, hf->cmd_queue[hf->cmd_head]);
            type = hf->cmd_queue_type[hf->cmd_head];
            hf->cmd_head = (hf->cmd_head + 1) % BLE_BR_HFP_HF_CMD_QUEUE_LEN;
            hf->cmd_count--;
            count--;
        } else {
            break;
        }

        rc = ble_br_hfp_hf_cmd_tx(hf, cmd, type);
        if (rc != 0) {
            ble_br_hfp_hf_cmd_done(hf, type, rc, -1);
        }
    }
}

static void ble_br_hfp_hf_indicators_held(struct ble_br_hfp_hf *hf);

static void
ble_br_hfp_hf_slc_next(struct ble_br_hfp_hf *hf)
{
    struct ble_br_hfp_hf_event event;
    char cmd[BLE_BR_HFP_HF_CMD_MAX_LEN + 1];
    uint16_t features;
    int rc;

    switch (hf->slc_step) {
    case BLE_BR_HFP_HF_SLC_BRSF:
        features = BLE_BR_HFP_HF_FEAT_CLI | BLE_BR_HFP_HF_FEAT_VOLUME;
        if (ble_br_gap_local_features() & BLE_HCI_LMP_FEAT_EDR_ESCO_2M) {
            features |= BLE_BR_HFP_HF_FEAT_ESCO_S4;
        }
#if MYNEWT_VAL(BLE_BREDR_HFP_HF_WBS)
        features |= BLE_BR_HFP_HF_FEAT_CODEC_NEG;
#endif
#if MYNEWT_VAL(BLE_BREDR_HFP_HF_ECNR)
        features |= BLE_BR_HFP_HF_FEAT_ECNR;
#endif
        snprintf(cmd, sizeof(cmd), "AT+BRSF=%u\r", features);
        rc = ble_br_hfp_hf_cmd_tx(hf, cmd, BLE_BR_HFP_HF_CMD_INTERNAL);
        break;

    case BLE_BR_HFP_HF_SLC_BAC:
        if (ble_br_hfp_hf_codec_neg(hf)) {
            rc = ble_br_hfp_hf_cmd_tx(hf, ble_br_hfp_hf_cmd_bac(),
                                      BLE_BR_HFP_HF_CMD_INTERNAL);
            break;
        }
        hf->slc_step++;
        /* Fall through */

    case BLE_BR_HFP_HF_SLC_CIND_TEST:
        rc = ble_br_hfp_hf_cmd_tx(hf, "AT+CIND=?\r", BLE_BR_HFP_HF_CMD_INTERNAL);
        break;

    case BLE_BR_HFP_HF_SLC_CIND_READ:
        rc = ble_br_hfp_hf_cmd_tx(hf, "AT+CIND?\r", BLE_BR_HFP_HF_CMD_INTERNAL);
        break;

    case BLE_BR_HFP_HF_SLC_CMER:
        rc = ble_br_hfp_hf_cmd_tx(hf, "AT+CMER=3,0,0,1\r", BLE_BR_HFP_HF_CMD_INTERNAL);
        break;

    default:
        hf->state = BLE_BR_HFP_HF_STATE_CONNECTED;

        /*
         * The settings of the connection, then the gains: the audio
         * gateway is to know them from the start
         */
        hf->auto_cmds |= BLE_BR_HFP_HF_AUTO_CLIP;
        if (hf->ag_features & BLE_BR_HFP_AG_FEAT_EXT_ERR) {
            hf->auto_cmds |= BLE_BR_HFP_HF_AUTO_CMEE;
        }
        if (ble_br_hfp_hf_spk_gain >= 0) {
            hf->auto_cmds |= BLE_BR_HFP_HF_AUTO_VGS;
        }
        if (ble_br_hfp_hf_mic_gain >= 0) {
            hf->auto_cmds |= BLE_BR_HFP_HF_AUTO_VGM;
        }
        ble_br_hfp_hf_cmd_next(hf);

        memset(&event, 0, sizeof(event));
        event.type = BLE_BR_HFP_HF_EVENT_CONNECT;
        ble_br_hfp_hf_event(hf, &event);

        /* What the audio gateway told of itself during the setup */
        if (hf->state == BLE_BR_HFP_HF_STATE_CONNECTED) {
            ble_br_hfp_hf_indicators_held(hf);
        }

        if (hf->state == BLE_BR_HFP_HF_STATE_CONNECTED && hf->inband_ring) {
            memset(&event, 0, sizeof(event));
            event.type = BLE_BR_HFP_HF_EVENT_INBAND_RING;
            event.inband_ring.enabled = true;
            ble_br_hfp_hf_event(hf, &event);
        }
        return;
    }

    if (rc != 0) {
        ble_br_hfp_hf_close(hf, rc);
    }
}

/* What the setup of the connection does without, when it is refused */
static void
ble_br_hfp_hf_slc_refused(struct ble_br_hfp_hf *hf)
{
    switch (hf->slc_step) {
    case BLE_BR_HFP_HF_SLC_BAC:
        /* No codec negotiation with this audio gateway: CVSD only */
        hf->ag_features &= ~BLE_BR_HFP_AG_FEAT_CODEC_NEG;
        hf->auto_cmds &= ~BLE_BR_HFP_HF_AUTO_BCS;
        hf->codec = BLE_BR_HFP_HF_CODEC_CVSD;
        break;

    case BLE_BR_HFP_HF_SLC_CIND_TEST:
        /* No indicators: their changes cannot be told */
        memset(hf->ind_map, 0, sizeof(hf->ind_map));
        hf->ind_held = 0;
        break;

    default:
        break;
    }
}

/* cme_error is negative if the audio gateway gave no reason */
static void
ble_br_hfp_hf_rx_result(struct ble_br_hfp_hf *hf, int status, int cme_error)
{
    uint8_t type;

    if (!hf->cmd_pending) {
        return;
    }

    hf->cmd_pending = false;
    type = hf->cmd_type;

    if (hf->state == BLE_BR_HFP_HF_STATE_SLC) {
        /* An audio gateway that lacks a command still gets a connection */
        if (status != 0) {
            ble_br_hfp_hf_slc_refused(hf);
        }
        hf->slc_step++;
        ble_br_hfp_hf_slc_next(hf);
        return;
    }

    if (hf->cmd_late) {
        /* Who waited was told of the timeout already */
        hf->cmd_late = false;
    } else {
        ble_br_hfp_hf_cmd_done(hf, type, status, cme_error);
    }

    ble_br_hfp_hf_cmd_next(hf);
}

/* The position and the value are as the audio gateway gave them */
static void
ble_br_hfp_hf_indicator(struct ble_br_hfp_hf *hf, long pos, long value)
{
    struct ble_br_hfp_hf_event event;
    uint8_t id;

    if (pos < 1 || pos > BLE_BR_HFP_HF_MAX_INDICATORS || value < 0 ||
        value > UINT8_MAX || hf->ind_map[pos - 1] == 0) {
        return;
    }
    id = hf->ind_map[pos - 1] - 1;

    if (hf->state != BLE_BR_HFP_HF_STATE_CONNECTED) {
        hf->ind_val[id] = value;
        hf->ind_held |= 1 << id;
        return;
    }

    memset(&event, 0, sizeof(event));
    event.type = BLE_BR_HFP_HF_EVENT_INDICATOR;
    event.indicator.id = id;
    event.indicator.value = value;
    ble_br_hfp_hf_event(hf, &event);
}

/* Tells the indicators that were held, in the order of the audio gateway */
static void
ble_br_hfp_hf_indicators_held(struct ble_br_hfp_hf *hf)
{
    struct ble_br_hfp_hf_event event;
    uint8_t held = hf->ind_held;
    uint8_t id;
    int pos;

    hf->ind_held = 0;

    for (pos = 0; pos < BLE_BR_HFP_HF_MAX_INDICATORS; pos++) {
        /* The application may end the connection as it is told */
        if (hf->state != BLE_BR_HFP_HF_STATE_CONNECTED) {
            return;
        }

        if (hf->ind_map[pos] == 0) {
            continue;
        }
        id = hf->ind_map[pos] - 1;
        if (!(held & (1 << id))) {
            continue;
        }
        held &= ~(1 << id);

        memset(&event, 0, sizeof(event));
        event.type = BLE_BR_HFP_HF_EVENT_INDICATOR;
        event.indicator.id = id;
        event.indicator.value = hf->ind_val[id];
        ble_br_hfp_hf_event(hf, &event);
    }
}

/* +CIND: ("call",(0,1)),("callsetup",(0-3)),... */
static void
ble_br_hfp_hf_rx_cind_test(struct ble_br_hfp_hf *hf, const char *args)
{
    const char *end;
    uint8_t pos;
    int i;

    memset(hf->ind_map, 0, sizeof(hf->ind_map));
    hf->ind_held = 0;

    for (pos = 0; pos < BLE_BR_HFP_HF_MAX_INDICATORS; pos++) {
        args = strchr(args, '"');
        if (args == NULL) {
            return;
        }
        args++;
        end = strchr(args, '"');
        if (end == NULL) {
            return;
        }

        for (i = 0; i < BLE_BR_HFP_HF_IND_COUNT; i++) {
            if (strlen(ble_br_hfp_hf_ind_names[i]) == (size_t)(end - args) &&
                strncmp(ble_br_hfp_hf_ind_names[i], args, end - args) == 0) {
                hf->ind_map[pos] = i + 1;
            }
        }

        /* Past the name and the values, which are quoted nowhere */
        args = end + 1;
    }
}

/* +CIND: 1,0,0,... */
static void
ble_br_hfp_hf_rx_cind_read(struct ble_br_hfp_hf *hf, const char *args)
{
    char *end;
    long value;
    long pos;

    for (pos = 1; pos <= BLE_BR_HFP_HF_MAX_INDICATORS; pos++) {
        value = strtol(args, &end, 10);
        if (end == args) {
            return;
        }
        ble_br_hfp_hf_indicator(hf, pos, value);

        args = strchr(end, ',');
        if (args == NULL) {
            return;
        }
        args++;
    }
}

/* +CLIP: "<number>",<type>[,...], the number with or without quotes */
static void
ble_br_hfp_hf_rx_clip(struct ble_br_hfp_hf *hf, const char *args)
{
    struct ble_br_hfp_hf_event event;
    const char *rest;
    char *end;
    size_t len;
    long type;

    memset(&event, 0, sizeof(event));
    event.type = BLE_BR_HFP_HF_EVENT_CLIP;

    while (*args == ' ') {
        args++;
    }

    if (*args == '"') {
        args++;
        rest = strchr(args, '"');
        if (rest == NULL) {
            ble_br_hfp_hf_event(hf, &event);
            return;
        }
        len = rest - args;
        rest++;
    } else {
        len = strcspn(args, ",");
        rest = args + len;
        while (len > 0 && args[len - 1] == ' ') {
            len--;
        }
    }

    len = BLE_BR_MIN(len, BLE_BR_HFP_HF_NUMBER_MAX_LEN);
    memcpy(event.clip.number, args, len);

    while (*rest == ' ') {
        rest++;
    }
    if (*rest == ',') {
        type = strtol(rest + 1, &end, 10);
        if (end != rest + 1 && type >= 0 && type <= UINT8_MAX) {
            event.clip.type = type;
        }
    }

    ble_br_hfp_hf_event(hf, &event);
}

/* The audio gateway selects the codec of the next audio connection */
static void
ble_br_hfp_hf_rx_bcs(struct ble_br_hfp_hf *hf, const char *args)
{
    long id;

    if (!ble_br_hfp_hf_codec_neg(hf) || (hf->state != BLE_BR_HFP_HF_STATE_SLC &&
                                         hf->state != BLE_BR_HFP_HF_STATE_CONNECTED)) {
        return;
    }

    id = strtol(args, NULL, 10);
    if (id == BLE_BR_HFP_HF_CODEC_CVSD ||
        (id == BLE_BR_HFP_HF_CODEC_MSBC && ble_br_hfp_hf_has_msbc())) {
        hf->codec = id;
        hf->bcs_id = id;
    } else {
        hf->bcs_id = 0;
    }

    /* The answer goes once the connection is up and its turn comes */
    hf->auto_cmds |= BLE_BR_HFP_HF_AUTO_BCS;
    ble_br_hfp_hf_cmd_next(hf);
}

/* The audio gateway tells whether it sends its ring tone over the audio */
static void
ble_br_hfp_hf_rx_bsir(struct ble_br_hfp_hf *hf, const char *args)
{
    struct ble_br_hfp_hf_event event;
    bool enabled;
    char *end;
    long value;

    while (*args == ' ') {
        args++;
    }
    if (*args != ':') {
        return;
    }

    value = strtol(args + 1, &end, 10);
    if (end == args + 1 || (value != 0 && value != 1)) {
        return;
    }

    enabled = value != 0;
    if (enabled == hf->inband_ring) {
        return;
    }
    hf->inband_ring = enabled;

    /* Told with the connection, when that is not up yet */
    if (hf->state != BLE_BR_HFP_HF_STATE_CONNECTED) {
        return;
    }

    memset(&event, 0, sizeof(event));
    event.type = BLE_BR_HFP_HF_EVENT_INBAND_RING;
    event.inband_ring.enabled = enabled;
    ble_br_hfp_hf_event(hf, &event);
}

/* +CME ERROR: <code> */
static void
ble_br_hfp_hf_rx_cme_error(struct ble_br_hfp_hf *hf, const char *args)
{
    int cme_error = -1;
    char *end;
    long value;

    while (*args == ' ') {
        args++;
    }
    if (*args == ':') {
        value = strtol(args + 1, &end, 10);
        if (end != args + 1 && value >= 0 && value <= UINT16_MAX) {
            cme_error = value;
        }
    }

    ble_br_hfp_hf_rx_result(hf, BLE_HS_EREJECT, cme_error);
}

/* +VGS: <gain> or +VGM: <gain>, where = may stand for the colon */
static void
ble_br_hfp_hf_rx_gain(struct ble_br_hfp_hf *hf, const char *args,
                      uint8_t event_type, int8_t *gain)
{
    struct ble_br_hfp_hf_event event;
    char *end;
    long value;

    if (*args != ':' && *args != '=') {
        return;
    }

    value = strtol(args + 1, &end, 10);
    if (end == args + 1 || value < 0 || value > BLE_BR_HFP_HF_VOLUME_MAX) {
        return;
    }

    /* The gain the audio gateway is told later is the one in use */
    if (*gain >= 0) {
        *gain = value;
    }

    memset(&event, 0, sizeof(event));
    event.type = event_type;
    if (event_type == BLE_BR_HFP_HF_EVENT_VOLUME) {
        event.volume.gain = value;
    } else {
        event.mic_gain.gain = value;
    }
    ble_br_hfp_hf_event(hf, &event);
}

static void
ble_br_hfp_hf_rx_line(struct ble_br_hfp_hf *hf, const char *line)
{
    struct ble_br_hfp_hf_event event;
    const char *args;
    char *end;
    long value;
    long pos;

    memset(&event, 0, sizeof(event));

    BLE_HS_LOG(DEBUG, "hfp rx: %s\n", line);

    if (strcmp(line, "OK") == 0) {
        ble_br_hfp_hf_rx_result(hf, 0, -1);
    } else if (strcmp(line, "ERROR") == 0) {
        ble_br_hfp_hf_rx_result(hf, BLE_HS_EREJECT, -1);
    } else if (strncmp(line, "+CME ERROR", 10) == 0) {
        ble_br_hfp_hf_rx_cme_error(hf, line + 10);
    } else if (strcmp(line, "RING") == 0) {
        /* Of no use to an application that knows of no connection yet */
        if (hf->state == BLE_BR_HFP_HF_STATE_CONNECTED) {
            event.type = BLE_BR_HFP_HF_EVENT_RING;
            ble_br_hfp_hf_event(hf, &event);
        }
    } else if (strncmp(line, "+BRSF:", 6) == 0) {
        /* Only as the answer to the features of the host: what follows
         * in the setup was decided with them
         */
        if (hf->state == BLE_BR_HFP_HF_STATE_SLC &&
            hf->slc_step == BLE_BR_HFP_HF_SLC_BRSF && hf->cmd_pending) {
            hf->ag_features = strtoul(line + 6, NULL, 10);
            hf->inband_ring = (hf->ag_features & BLE_BR_HFP_AG_FEAT_INBAND) != 0;
        }
    } else if (strncmp(line, "+CIND:", 6) == 0) {
        if (hf->slc_step == BLE_BR_HFP_HF_SLC_CIND_TEST) {
            ble_br_hfp_hf_rx_cind_test(hf, line + 6);
        } else {
            ble_br_hfp_hf_rx_cind_read(hf, line + 6);
        }
    } else if (strncmp(line, "+CIEV:", 6) == 0) {
        pos = strtol(line + 6, &end, 10);
        if (end != line + 6 && *end == ',') {
            args = end + 1;
            value = strtol(args, &end, 10);
            if (end != args) {
                ble_br_hfp_hf_indicator(hf, pos, value);
            }
        }
    } else if (strncmp(line, "+CLIP:", 6) == 0) {
        if (hf->state == BLE_BR_HFP_HF_STATE_CONNECTED) {
            ble_br_hfp_hf_rx_clip(hf, line + 6);
        }
    } else if (strncmp(line, "+BCS:", 5) == 0) {
        ble_br_hfp_hf_rx_bcs(hf, line + 5);
    } else if (strncmp(line, "+BSIR", 5) == 0) {
        ble_br_hfp_hf_rx_bsir(hf, line + 5);
    } else if (strncmp(line, "+VGS", 4) == 0) {
        ble_br_hfp_hf_rx_gain(hf, line + 4, BLE_BR_HFP_HF_EVENT_VOLUME,
                              &ble_br_hfp_hf_spk_gain);
    } else if (strncmp(line, "+VGM", 4) == 0) {
        ble_br_hfp_hf_rx_gain(hf, line + 4, BLE_BR_HFP_HF_EVENT_MIC_GAIN,
                              &ble_br_hfp_hf_mic_gain);
    }
}

static void
ble_br_hfp_hf_dlc_connected(struct ble_br_rfcomm_dlc *dlc, int status, void *arg)
{
    struct ble_br_hfp_hf *hf = arg;

    /* Not the link the audio gateway is waited on: one given up since */
    if (hf->state != BLE_BR_HFP_HF_STATE_CONNECTING || hf->dlc != dlc) {
        if (status == 0) {
            ble_br_rfcomm_disconnect(dlc);
        }
        return;
    }

    if (status != 0) {
        hf->dlc = NULL;
        ble_br_hfp_hf_close(hf, status);
        return;
    }

    hf->state = BLE_BR_HFP_HF_STATE_SLC;
    hf->slc_step = BLE_BR_HFP_HF_SLC_BRSF;
    hf->ag_features = 0;
    hf->codec = BLE_BR_HFP_HF_CODEC_CVSD;
    hf->inband_ring = false;
    memset(hf->ind_map, 0, sizeof(hf->ind_map));
    hf->ind_held = 0;
    hf->cmd_pending = false;
    hf->cmd_late = false;
    hf->cmd_count = 0;
    hf->auto_cmds = 0;
    hf->audio_req = false;
    hf->audio_wait = false;
    hf->audio_setup = false;
    hf->audio_cancel = false;
    hf->line_len = 0;
    hf->line_overflow = false;

    ble_br_hfp_hf_slc_next(hf);
}

static void
ble_br_hfp_hf_dlc_disconnected(struct ble_br_rfcomm_dlc *dlc, void *arg)
{
    struct ble_br_hfp_hf *hf = arg;

    if (hf->dlc != dlc) {
        return;
    }

    hf->dlc = NULL;
    ble_br_hfp_hf_close(hf, BLE_HS_ENOTCONN);
}

static void
ble_br_hfp_hf_dlc_recv(struct ble_br_rfcomm_dlc *dlc, const uint8_t *data,
                       uint16_t len, void *arg)
{
    struct ble_br_hfp_hf *hf = arg;
    const char *line;
    bool overflow;
    uint16_t i;
    char c;

    for (i = 0; i < len; i++) {
        c = data[i];

        if (c != '\r' && c != '\n') {
            if (hf->line_len < BLE_BR_HFP_HF_LINE_MAX_LEN) {
                hf->line[hf->line_len++] = c;
            } else {
                hf->line_overflow = true;
            }
            continue;
        }

        /* Without the spaces around it */
        while (hf->line_len > 0 && hf->line[hf->line_len - 1] == ' ') {
            hf->line_len--;
        }
        hf->line[hf->line_len] = '\0';
        line = hf->line;
        while (*line == ' ') {
            line++;
        }

        overflow = hf->line_overflow;
        hf->line_len = 0;
        hf->line_overflow = false;

        /* A line that is not whole means nothing */
        if (overflow || *line == '\0') {
            continue;
        }

        ble_br_hfp_hf_rx_line(hf, line);

        /* A line may have ended the connection */
        if (hf->dlc != dlc) {
            return;
        }
    }
}

static const struct ble_br_rfcomm_dlc_ops ble_br_hfp_hf_dlc_ops = {
    .connected = ble_br_hfp_hf_dlc_connected,
    .disconnected = ble_br_hfp_hf_dlc_disconnected,
    .recv = ble_br_hfp_hf_dlc_recv,
};

static int
ble_br_hfp_hf_rfcomm_accept(uint16_t conn_handle, struct ble_br_rfcomm_dlc *dlc,
                            const struct ble_br_rfcomm_dlc_ops **ops, void **arg)
{
    struct ble_br_hfp_hf *hf;

    /* One connection with each audio gateway */
    if (ble_br_hfp_hf_find(conn_handle) != NULL) {
        return BLE_HS_EBUSY;
    }

    hf = ble_br_hfp_hf_alloc(conn_handle, BLE_BR_HFP_HF_STATE_CONNECTING);
    if (hf == NULL) {
        return BLE_HS_EBUSY;
    }
    hf->dlc = dlc;

    *ops = &ble_br_hfp_hf_dlc_ops;
    *arg = hf;

    return 0;
}

static struct ble_br_rfcomm_server ble_br_hfp_hf_rfcomm_server = {
    .channel = BLE_BR_HFP_HF_CHANNEL,
    .accept = ble_br_hfp_hf_rfcomm_accept,
};

static void
ble_br_hfp_hf_sdp_done(uint16_t conn_handle, int status, uint8_t channel, void *arg)
{
    struct ble_br_hfp_hf *hf = arg;

    if (hf->state != BLE_BR_HFP_HF_STATE_DISCOVERING || hf->conn_handle != conn_handle) {
        return;
    }

    if (status == 0 && channel == 0) {
        status = BLE_HS_ENOENT;
    }
    if (status == 0) {
        hf->state = BLE_BR_HFP_HF_STATE_CONNECTING;
        status = ble_br_rfcomm_connect(conn_handle, channel,
                                       &ble_br_hfp_hf_dlc_ops, hf, &hf->dlc);
    }
    if (status != 0) {
        ble_br_hfp_hf_close(hf, status);
    }
}

static int
ble_br_hfp_hf_discover(struct ble_br_hfp_hf *hf)
{
    hf->state = BLE_BR_HFP_HF_STATE_DISCOVERING;

    return ble_br_sdp_find_rfcomm(hf->conn_handle, BLE_BR_SDP_UUID_HANDSFREE_AG,
                                  ble_br_hfp_hf_sdp_done, hf);
}

void
ble_br_hfp_hf_enc_change(uint16_t conn_handle, int status)
{
    struct ble_br_hfp_hf *hf;

    hf = ble_br_hfp_hf_find(conn_handle);
    if (hf == NULL || hf->state != BLE_BR_HFP_HF_STATE_SECURING) {
        return;
    }

    if (status == 0) {
        status = ble_br_hfp_hf_discover(hf);
    }
    if (status != 0) {
        ble_br_hfp_hf_close(hf, status);
    }
}

static void
ble_br_hfp_hf_conn_timer(struct ble_br_hfp_hf *hf, ble_npl_time_t now, int32_t *ticks)
{
    struct ble_br_hfp_hf_event event;

    if (hf->state != BLE_BR_HFP_HF_STATE_IDLE && hf->cmd_pending &&
        ble_br_hs_expired(hf->cmd_exp, now, ticks)) {
        if (hf->state != BLE_BR_HFP_HF_STATE_CONNECTED) {
            /* No connection with an audio gateway that stops answering */
            ble_br_hfp_hf_close(hf, BLE_HS_ETIMEOUT);
        } else if (hf->cmd_late) {
            /* The answer does not come anymore: the next command may go */
            hf->cmd_pending = false;
            hf->cmd_late = false;
            ble_br_hfp_hf_cmd_next(hf);
        } else {
            /* The command is over; the ones after it wait for its answer */
            hf->cmd_late = true;
            hf->cmd_exp = ble_br_hs_deadline(BLE_BR_HFP_HF_CMD_LATE_TIMEOUT);
            ble_br_hfp_hf_cmd_done(hf, hf->cmd_type, BLE_HS_ETIMEOUT, -1);
        }

        /* A command may wait for its answer from now */
        if (hf->state != BLE_BR_HFP_HF_STATE_IDLE && hf->cmd_pending) {
            ble_br_hs_expired(hf->cmd_exp, now, ticks);
        }
    }

    /* The audio gateway agreed to the audio, then did not set it up */
    if (hf->audio_wait && ble_br_hs_expired(hf->audio_exp, now, ticks)) {
        hf->audio_req = false;
        hf->audio_wait = false;
        hf->audio_cancel = false;

        memset(&event, 0, sizeof(event));
        event.type = BLE_BR_HFP_HF_EVENT_AUDIO_CONNECT;
        event.audio_connect.status = BLE_HS_ETIMEOUT;
        event.audio_connect.sco_handle = BLE_HS_CONN_HANDLE_NONE;
        ble_br_hfp_hf_event(hf, &event);
    }
}

void
ble_br_hfp_hf_timer(ble_npl_time_t now, int32_t *ticks)
{
    int i;

    for (i = 0; i < MYNEWT_VAL(BLE_BREDR_HFP_HF_MAX_CONNECTIONS); i++) {
        ble_br_hfp_hf_conn_timer(&ble_br_hfp_hf_conns[i], now, ticks);
    }
}

void
ble_br_hfp_hf_conn_broken(uint16_t conn_handle)
{
    struct ble_br_hfp_hf *hf;

    hf = ble_br_hfp_hf_find(conn_handle);
    if (hf != NULL) {
        hf->dlc = NULL;
        ble_br_hfp_hf_close(hf, BLE_HS_ENOTCONN);
    }
}

/*
 * How the audio connection the audio gateway sets up is accepted: with any
 * latency and retransmission effort, and all the packet types of the link
 * the controller has, which the settings of the profile are among
 */
static void
ble_br_hfp_hf_sco_accept_params(struct ble_br_hfp_hf *hf, uint8_t link_type,
                                struct ble_br_sco_params *params)
{
    uint64_t features;

    features = ble_br_gap_local_features();

    if (hf->codec == BLE_BR_HFP_HF_CODEC_MSBC) {
        params->voice_setting = BLE_HCI_VOICE_SETTING_PCM16_TRANSPARENT;
    } else {
        params->voice_setting = BLE_HCI_VOICE_SETTING_PCM16_CVSD;
    }
    params->max_latency = BLE_HCI_SYNCH_LATENCY_DONT_CARE;
    params->retrans_effort = BLE_HCI_SYNCH_RETRANS_DONT_CARE;

    if (link_type == BLE_HCI_LINK_TYPE_ESCO) {
        /* EV3 comes with eSCO; 2-EV3 is used unless it is excluded */
        params->pkt_type = BLE_HCI_SYNCH_PKT_EV3 | BLE_BR_HFP_PKT_NO_EDR_BUT_2EV3;
        if (!(features & BLE_HCI_LMP_FEAT_EDR_ESCO_2M)) {
            params->pkt_type |= BLE_HCI_SYNCH_PKT_NO_2EV3;
        }
    } else {
        /* HV1 comes with SCO */
        params->pkt_type = BLE_HCI_SYNCH_PKT_HV1 | BLE_BR_HFP_PKT_NO_EDR;
        if (features & BLE_HCI_LMP_FEAT_HV3) {
            params->pkt_type |= BLE_HCI_SYNCH_PKT_HV3;
        }
    }
}

static int
ble_br_hfp_hf_sco_accept(const uint8_t *addr, uint8_t link_type,
                         struct ble_br_sco_params *params)
{
    struct ble_br_hfp_hf *hf;

    hf = ble_br_hfp_hf_find_by_addr(addr);
    if (hf == NULL || hf->state != BLE_BR_HFP_HF_STATE_CONNECTED) {
        return BLE_HS_EREJECT;
    }

    ble_br_hfp_hf_sco_accept_params(hf, link_type, params);

    return 0;
}

/* Whether the controller and the audio gateway have what a setting needs */
static bool
ble_br_hfp_hf_setting_supported(struct ble_br_hfp_hf *hf, uint8_t setting)
{
    uint64_t features;

    features = ble_br_gap_local_features();

    switch (ble_br_hfp_hf_settings[setting].need) {
    case BLE_BR_HFP_SETTING_NEED_EDR_S4:
        return (features & BLE_HCI_LMP_FEAT_EDR_ESCO_2M) &&
               (hf->ag_features & BLE_BR_HFP_AG_FEAT_ESCO_S4);

    case BLE_BR_HFP_SETTING_NEED_EDR:
        return (features & BLE_HCI_LMP_FEAT_EDR_ESCO_2M) != 0;

    case BLE_BR_HFP_SETTING_NEED_ESCO:
        return (features & BLE_HCI_LMP_FEAT_ESCO_EV3) != 0;

    case BLE_BR_HFP_SETTING_NEED_HV3:
        return (features & BLE_HCI_LMP_FEAT_HV3) != 0;

    default:
        return (features & BLE_HCI_LMP_FEAT_SCO) != 0;
    }
}

/* Whether a failure means the settings of the connection were not taken */
static bool
ble_br_hfp_hf_setting_refused(int status)
{
    switch (status) {
    case BLE_HS_HCI_ERR(BLE_ERR_CONN_REJ_RESOURCES):
    case BLE_HS_HCI_ERR(BLE_ERR_UNSUPPORTED):
    case BLE_HS_HCI_ERR(BLE_ERR_INV_HCI_CMD_PARMS):
    case BLE_HS_HCI_ERR(BLE_ERR_UNSUPP_REM_FEATURE):
    case BLE_HS_HCI_ERR(BLE_ERR_SCO_OFFSET):
    case BLE_HS_HCI_ERR(BLE_ERR_SCO_ITVL):
    case BLE_HS_HCI_ERR(BLE_ERR_SCO_AIR_MODE):
    case BLE_HS_HCI_ERR(BLE_ERR_INV_LMP_LL_PARM):
    case BLE_HS_HCI_ERR(BLE_ERR_UNSPECIFIED):
    case BLE_HS_HCI_ERR(BLE_ERR_UNSUPP_LMP_LL_PARM):
        return true;

    default:
        return false;
    }
}

/*
 * Sets the audio connection up with CVSD, with a setting or, if the
 * controller refuses it, with the ones after it. BLE_HS_ENOTSUP if none is
 * left.
 */
static int
ble_br_hfp_hf_audio_setup(struct ble_br_hfp_hf *hf, uint8_t setting)
{
    struct ble_br_sco_params params;
    int rc;

    rc = BLE_HS_ENOTSUP;

    for (; setting < BLE_BR_HFP_HF_NUM_SETTINGS; setting++) {
        if (!ble_br_hfp_hf_setting_supported(hf, setting)) {
            continue;
        }

        params.voice_setting = BLE_HCI_VOICE_SETTING_PCM16_CVSD;
        params.max_latency = ble_br_hfp_hf_settings[setting].max_latency;
        params.retrans_effort = ble_br_hfp_hf_settings[setting].retrans_effort;
        params.pkt_type = ble_br_hfp_hf_settings[setting].pkt_type;

        rc = ble_br_sco_connect(hf->conn_handle, &params);
        if (rc == 0) {
            hf->audio_setup = true;
            hf->audio_setting = setting;
            return 0;
        }
        if (!ble_br_hfp_hf_setting_refused(rc)) {
            break;
        }
    }

    return rc;
}

static void
ble_br_hfp_hf_sco_connected(const uint8_t *addr, int status, uint16_t sco_handle)
{
    struct ble_br_hfp_hf_event event;
    struct ble_br_sco_info info;
    struct ble_br_hfp_hf *hf;
    bool cancel = false;
    bool setup = false;
    int rc;

    hf = ble_br_hfp_hf_find_by_addr(addr);
    if (hf != NULL) {
        cancel = hf->audio_cancel;
        setup = hf->audio_setup;

        hf->audio_req = false;
        hf->audio_wait = false;
        hf->audio_setup = false;
        hf->audio_cancel = false;
    }

    /* Audio that outlived its service level connection has no owner */
    if (hf == NULL || hf->state != BLE_BR_HFP_HF_STATE_CONNECTED) {
        if (status == 0) {
            ble_br_sco_release(sco_handle);
        }
        return;
    }

    if (status != 0 && setup && !cancel && ble_br_hfp_hf_setting_refused(status)) {
        rc = ble_br_hfp_hf_audio_setup(hf, hf->audio_setting + 1);
        if (rc == 0) {
            return;
        }
        if (rc != BLE_HS_ENOTSUP) {
            status = rc;
        }
    }

    if (status == 0 && cancel) {
        /* The application gave the audio back as it was set up */
        ble_br_sco_release(sco_handle);
        status = BLE_HS_EDONE;
        sco_handle = BLE_HS_CONN_HANDLE_NONE;
    }

    memset(&event, 0, sizeof(event));
    event.type = BLE_BR_HFP_HF_EVENT_AUDIO_CONNECT;
    event.audio_connect.status = status;
    event.audio_connect.sco_handle = sco_handle;

    if (status == 0) {
        hf->sco_handle = sco_handle;
        event.audio_connect.codec = hf->codec;
        if (ble_br_sco_get_info(sco_handle, &info) == 0) {
            event.audio_connect.air_mode = info.air_mode;
            event.audio_connect.rx_pkt_len = info.rx_pkt_len;
            event.audio_connect.tx_pkt_len = info.tx_pkt_len;
        }
    }

    ble_br_hfp_hf_event(hf, &event);
}

/* The audio connection of an audio gateway, if it is one's */
static struct ble_br_hfp_hf *
ble_br_hfp_hf_find_by_sco(uint16_t sco_handle)
{
    int i;

    for (i = 0; i < MYNEWT_VAL(BLE_BREDR_HFP_HF_MAX_CONNECTIONS); i++) {
        if (ble_br_hfp_hf_conns[i].state != BLE_BR_HFP_HF_STATE_IDLE &&
            ble_br_hfp_hf_conns[i].sco_handle == sco_handle) {
            return &ble_br_hfp_hf_conns[i];
        }
    }

    return NULL;
}

static void
ble_br_hfp_hf_sco_changed(uint16_t sco_handle)
{
    struct ble_br_hfp_hf_event event;
    struct ble_br_sco_info info;
    struct ble_br_hfp_hf *hf;

    hf = ble_br_hfp_hf_find_by_sco(sco_handle);
    if (hf == NULL || ble_br_sco_get_info(sco_handle, &info) != 0) {
        return;
    }

    memset(&event, 0, sizeof(event));
    event.type = BLE_BR_HFP_HF_EVENT_AUDIO_CHANGE;
    event.audio_change.sco_handle = sco_handle;
    event.audio_change.rx_pkt_len = info.rx_pkt_len;
    event.audio_change.tx_pkt_len = info.tx_pkt_len;
    ble_br_hfp_hf_event(hf, &event);
}

static void
ble_br_hfp_hf_sco_disconnected(uint16_t sco_handle, int reason)
{
    struct ble_br_hfp_hf_event event;
    struct ble_br_hfp_hf *hf;

    /* Already told, when the service level connection ended first */
    hf = ble_br_hfp_hf_find_by_sco(sco_handle);
    if (hf == NULL) {
        return;
    }

    memset(&event, 0, sizeof(event));
    event.type = BLE_BR_HFP_HF_EVENT_AUDIO_DISCONNECT;
    event.audio_disconnect.sco_handle = sco_handle;

    hf->sco_handle = BLE_HS_CONN_HANDLE_NONE;

    ble_br_hfp_hf_event(hf, &event);
}

static const struct ble_br_sco_ops ble_br_hfp_hf_sco_ops = {
    .accept = ble_br_hfp_hf_sco_accept,
    .connected = ble_br_hfp_hf_sco_connected,
    .disconnected = ble_br_hfp_hf_sco_disconnected,
    .changed = ble_br_hfp_hf_sco_changed,
};

static int
ble_br_hfp_hf_connect_call(void *arg)
{
    struct ble_br_hfp_hf *hf;
    struct ble_br_conn *conn;
    int rc;

    conn = ble_br_conn_find(*(uint16_t *)arg);
    if (conn == NULL) {
        return BLE_HS_ENOTCONN;
    }

    if (ble_br_hfp_hf_find(conn->handle) != NULL) {
        return BLE_HS_EALREADY;
    }

    hf = ble_br_hfp_hf_alloc(conn->handle, BLE_BR_HFP_HF_STATE_SECURING);
    if (hf == NULL) {
        return BLE_HS_ENOMEM;
    }

    if (conn->sec_state.encrypted) {
        rc = ble_br_hfp_hf_discover(hf);
    } else {
        rc = ble_br_gap_security_initiate_conn(conn);
    }

    if (rc != 0) {
        hf->state = BLE_BR_HFP_HF_STATE_IDLE;
        hf->conn_handle = BLE_HS_CONN_HANDLE_NONE;
    }

    return rc;
}

int
ble_br_hfp_hf_connect(uint16_t conn_handle)
{
    return ble_br_hs_call(ble_br_hfp_hf_connect_call, &conn_handle);
}

static int
ble_br_hfp_hf_disconnect_call(void *arg)
{
    struct ble_br_hfp_hf *hf;

    /* Nothing is left to end of a connection that is being closed */
    hf = ble_br_hfp_hf_find(*(uint16_t *)arg);
    if (hf == NULL || hf->state == BLE_BR_HFP_HF_STATE_CLOSING) {
        return BLE_HS_ENOTCONN;
    }

    ble_br_hfp_hf_close(hf, BLE_HS_EDONE);

    return 0;
}

int
ble_br_hfp_hf_disconnect(uint16_t conn_handle)
{
    return ble_br_hs_call(ble_br_hfp_hf_disconnect_call, &conn_handle);
}

struct ble_br_hfp_hf_cmd_arg {
    uint16_t conn_handle;
    const char *cmd;
    uint8_t type;
};

static int
ble_br_hfp_hf_cmd_call(void *arg)
{
    struct ble_br_hfp_hf_cmd_arg *args = arg;
    struct ble_br_hfp_hf *hf;

    hf = ble_br_hfp_hf_find(args->conn_handle);
    if (hf == NULL || hf->state != BLE_BR_HFP_HF_STATE_CONNECTED) {
        return BLE_HS_ENOTCONN;
    }

    return ble_br_hfp_hf_cmd(hf, args->cmd, args->type);
}

static int
ble_br_hfp_hf_cmd_api(uint16_t conn_handle, const char *cmd, uint8_t type)
{
    struct ble_br_hfp_hf_cmd_arg args = {
        .conn_handle = conn_handle,
        .cmd = cmd,
        .type = type,
    };

    return ble_br_hs_call(ble_br_hfp_hf_cmd_call, &args);
}

int
ble_br_hfp_hf_answer(uint16_t conn_handle)
{
    return ble_br_hfp_hf_cmd_api(conn_handle, "ATA\r", BLE_BR_HFP_HF_CMD_ANSWER);
}

int
ble_br_hfp_hf_hangup(uint16_t conn_handle)
{
    return ble_br_hfp_hf_cmd_api(conn_handle, "AT+CHUP\r", BLE_BR_HFP_HF_CMD_HANGUP);
}

int
ble_br_hfp_hf_redial(uint16_t conn_handle)
{
    return ble_br_hfp_hf_cmd_api(conn_handle, "AT+BLDN\r", BLE_BR_HFP_HF_CMD_REDIAL);
}

int
ble_br_hfp_hf_send_dtmf(uint16_t conn_handle, char digit)
{
    char cmd[BLE_BR_HFP_HF_CMD_MAX_LEN + 1];

    if (digit == '\0' || strchr("0123456789*#ABCD", digit) == NULL) {
        return BLE_HS_EINVAL;
    }

    snprintf(cmd, sizeof(cmd), "AT+VTS=%c\r", digit);

    return ble_br_hfp_hf_cmd_api(conn_handle, cmd, BLE_BR_HFP_HF_CMD_DTMF);
}

int
ble_br_hfp_hf_send_at(uint16_t conn_handle, const char *at)
{
    char cmd[BLE_BR_HFP_HF_CMD_MAX_LEN + 1];
    size_t len;
    size_t i;

    len = strlen(at);
    if (len <= 2 || len > BLE_BR_HFP_HF_AT_MAX_LEN || strncmp(at, "AT", 2) != 0) {
        return BLE_HS_EINVAL;
    }

    /* One command: nothing that ends the line or is not text */
    for (i = 0; i < len; i++) {
        if (at[i] < 0x20 || at[i] > 0x7e) {
            return BLE_HS_EINVAL;
        }
    }

    snprintf(cmd, sizeof(cmd), "%s\r", at);

    return ble_br_hfp_hf_cmd_api(conn_handle, cmd, BLE_BR_HFP_HF_CMD_AT);
}

int
ble_br_hfp_hf_dial(uint16_t conn_handle, const char *number)
{
    char cmd[BLE_BR_HFP_HF_CMD_MAX_LEN + 1];
    size_t len;
    size_t i;

    len = strlen(number);
    if (len == 0 || len > BLE_BR_HFP_HF_NUMBER_MAX_LEN) {
        return BLE_HS_EINVAL;
    }

    for (i = 0; i < len; i++) {
        if (strchr("0123456789*#+ABCD", number[i]) == NULL) {
            return BLE_HS_EINVAL;
        }
    }

    snprintf(cmd, sizeof(cmd), "ATD%s;\r", number);

    return ble_br_hfp_hf_cmd_api(conn_handle, cmd, BLE_BR_HFP_HF_CMD_DIAL);
}

struct ble_br_hfp_hf_gain_arg {
    uint16_t conn_handle;
    uint8_t gain;
    bool mic;
};

static int
ble_br_hfp_hf_gain_call(void *arg)
{
    struct ble_br_hfp_hf_gain_arg *args = arg;
    char cmd[BLE_BR_HFP_HF_CMD_MAX_LEN + 1];
    struct ble_br_hfp_hf *hf;
    uint8_t type;

    if (args->conn_handle != BLE_HS_CONN_HANDLE_NONE &&
        ble_br_conn_find(args->conn_handle) == NULL) {
        return BLE_HS_ENOTCONN;
    }

    if (args->mic) {
        ble_br_hfp_hf_mic_gain = args->gain;
        snprintf(cmd, sizeof(cmd), "AT+VGM=%u\r", args->gain);
        type = BLE_BR_HFP_HF_CMD_MIC_GAIN;
    } else {
        ble_br_hfp_hf_spk_gain = args->gain;
        snprintf(cmd, sizeof(cmd), "AT+VGS=%u\r", args->gain);
        type = BLE_BR_HFP_HF_CMD_VOLUME;
    }

    /* Kept for the audio gateway to be told once it is connected */
    hf = ble_br_hfp_hf_find(args->conn_handle);
    if (hf == NULL || hf->state != BLE_BR_HFP_HF_STATE_CONNECTED) {
        return 0;
    }

    return ble_br_hfp_hf_cmd(hf, cmd, type);
}

static int
ble_br_hfp_hf_gain_api(uint16_t conn_handle, uint8_t gain, bool mic)
{
    struct ble_br_hfp_hf_gain_arg args = {
        .conn_handle = conn_handle,
        .gain = gain,
        .mic = mic,
    };

    if (gain > BLE_BR_HFP_HF_VOLUME_MAX) {
        return BLE_HS_EINVAL;
    }

    return ble_br_hs_call(ble_br_hfp_hf_gain_call, &args);
}

int
ble_br_hfp_hf_set_volume(uint16_t conn_handle, uint8_t gain)
{
    return ble_br_hfp_hf_gain_api(conn_handle, gain, false);
}

int
ble_br_hfp_hf_set_mic_gain(uint16_t conn_handle, uint8_t gain)
{
    return ble_br_hfp_hf_gain_api(conn_handle, gain, true);
}

#if MYNEWT_VAL(BLE_BREDR_HFP_HF_ECNR)
static int
ble_br_hfp_hf_nrec_disable_call(void *arg)
{
    struct ble_br_hfp_hf *hf;

    hf = ble_br_hfp_hf_find(*(uint16_t *)arg);
    if (hf == NULL || hf->state != BLE_BR_HFP_HF_STATE_CONNECTED) {
        return BLE_HS_ENOTCONN;
    }

    if (!(hf->ag_features & BLE_BR_HFP_AG_FEAT_ECNR)) {
        return BLE_HS_ENOTSUP;
    }

    return ble_br_hfp_hf_cmd(hf, "AT+NREC=0\r", BLE_BR_HFP_HF_CMD_NREC);
}
#endif

int
ble_br_hfp_hf_nrec_disable(uint16_t conn_handle)
{
#if MYNEWT_VAL(BLE_BREDR_HFP_HF_ECNR)
    return ble_br_hs_call(ble_br_hfp_hf_nrec_disable_call, &conn_handle);
#else
    return BLE_HS_ENOTSUP;
#endif
}

static int
ble_br_hfp_hf_audio_connect_call(void *arg)
{
    struct ble_br_hfp_hf *hf;
    int rc;

    hf = ble_br_hfp_hf_find(*(uint16_t *)arg);
    if (hf == NULL || hf->state != BLE_BR_HFP_HF_STATE_CONNECTED) {
        return BLE_HS_ENOTCONN;
    }

    /* The audio gateway selects the codec, then sets the connection up */
    if (ble_br_hfp_hf_codec_neg(hf)) {
        if (hf->sco_handle != BLE_HS_CONN_HANDLE_NONE || hf->audio_req) {
            return BLE_HS_EALREADY;
        }

        rc = ble_br_hfp_hf_cmd(hf, "AT+BCC\r", BLE_BR_HFP_HF_CMD_BCC);
        if (rc == 0) {
            hf->audio_req = true;
        }

        return rc;
    }

    if (hf->audio_setup) {
        return BLE_HS_EALREADY;
    }

    /* From the setting the profile prefers down */
    return ble_br_hfp_hf_audio_setup(hf, 0);
}

int
ble_br_hfp_hf_audio_connect(uint16_t conn_handle)
{
    return ble_br_hs_call(ble_br_hfp_hf_audio_connect_call, &conn_handle);
}

static int
ble_br_hfp_hf_audio_disconnect_call(void *arg)
{
    struct ble_br_hfp_hf *hf;
    struct ble_br_conn *conn;

    hf = ble_br_hfp_hf_find(*(uint16_t *)arg);
    if (hf == NULL) {
        return BLE_HS_ENOTCONN;
    }

    /*
     * The audio being set up, by either side, is let go once the controller
     * is done; so is the one the audio gateway was asked for
     */
    conn = ble_br_conn_find(hf->conn_handle);
    if (hf->audio_setup || hf->audio_req ||
        (hf->state == BLE_BR_HFP_HF_STATE_CONNECTED && conn != NULL &&
         ble_br_sco_is_pending(conn->addr))) {
        hf->audio_cancel = true;
        return 0;
    }

    return ble_br_sco_disconnect(hf->sco_handle);
}

int
ble_br_hfp_hf_audio_disconnect(uint16_t conn_handle)
{
    return ble_br_hs_call(ble_br_hfp_hf_audio_disconnect_call, &conn_handle);
}

void
ble_br_hfp_hf_reset(void)
{
    struct ble_br_hfp_hf *hf;
    int i;

    memset(ble_br_hfp_hf_conns, 0, sizeof(ble_br_hfp_hf_conns));
    for (i = 0; i < MYNEWT_VAL(BLE_BREDR_HFP_HF_MAX_CONNECTIONS); i++) {
        hf = &ble_br_hfp_hf_conns[i];
        hf->conn_handle = BLE_HS_CONN_HANDLE_NONE;
        hf->sco_handle = BLE_HS_CONN_HANDLE_NONE;
        hf->codec = BLE_BR_HFP_HF_CODEC_CVSD;
    }

    ble_br_hfp_hf_cb = NULL;
    ble_br_hfp_hf_cb_arg = NULL;
    ble_br_hfp_hf_spk_gain = -1;
    ble_br_hfp_hf_mic_gain = -1;
}

int
ble_br_hfp_hf_init(ble_br_hfp_hf_event_fn *cb, void *cb_arg)
{
    int rc;

    if (cb == NULL) {
        return BLE_HS_EINVAL;
    }

    ble_br_hfp_hf_reset();
    ble_br_hfp_hf_cb = cb;
    ble_br_hfp_hf_cb_arg = cb_arg;

    rc = ble_br_sdp_register(&ble_br_hfp_hf_sdp_record);
    if (rc != 0) {
        return rc;
    }

    rc = ble_br_rfcomm_server_register(&ble_br_hfp_hf_rfcomm_server);
    if (rc != 0) {
        return rc;
    }

    ble_br_sco_set_ops(&ble_br_hfp_hf_sco_ops);

    return ble_br_gap_eir_add_uuid16(BLE_BR_SDP_UUID_HANDSFREE);
}

#endif
