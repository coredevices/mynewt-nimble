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

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "testutil/testutil.h"
#include "nimble/hci_common.h"
#include "host/ble_br_hfp_hf.h"
#include "ble_hs_test.h"
#include "ble_hs_test_util.h"
#include "ble_br_test_util.h"
#include "ble_br_sdp_priv.h"

#if MYNEWT_VAL(BLE_BREDR_HFP_HF)

#define BLE_BR_HFP_HF_TEST_EVENT_MAX 64

/* The link to the server of the host, when the peer starts the session. */
#define BLE_BR_HFP_HF_TEST_DLCI                                               \
    (MYNEWT_VAL(BLE_BREDR_HFP_HF_RFCOMM_CHANNEL) << 1)

/* Where the service of the peer is, and the link to it. */
#define BLE_BR_HFP_HF_TEST_AG_CHANNEL 3
#define BLE_BR_HFP_HF_TEST_AG_DLCI    (BLE_BR_HFP_HF_TEST_AG_CHANNEL << 1)

/* Features of the audio gateway: three-way calling and eSCO S4 settings,
 * the former only, both with codec negotiation, or both with echo
 * cancelling and noise reduction.
 */
#define BLE_BR_HFP_HF_TEST_AG_FEAT_S4    "2049"
#define BLE_BR_HFP_HF_TEST_AG_FEAT_NO_S4 "1"
#define BLE_BR_HFP_HF_TEST_AG_FEAT_CODEC "2561"
#define BLE_BR_HFP_HF_TEST_AG_FEAT_ECNR  "2051"

/* The same as the first ones, with an in-band ring tone or with extended
 * error result codes.
 */
#define BLE_BR_HFP_HF_TEST_AG_FEAT_INBAND  "2057"
#define BLE_BR_HFP_HF_TEST_AG_FEAT_EXT_ERR "2305"

/* The in-band ring tone and extended error result codes features of the
 * audio gateway.
 */
#define BLE_BR_HFP_HF_TEST_AG_INBAND  0x0008
#define BLE_BR_HFP_HF_TEST_AG_EXT_ERR 0x0100

/* The codec negotiation feature of the audio gateway. */
#define BLE_BR_HFP_HF_TEST_AG_CODEC_NEG 0x0200

/* How long the audio gateway takes to answer a command at most. */
#define BLE_BR_HFP_HF_TEST_CMD_TIMEOUT_MS 10000

/* How much longer the host waits for the answer of a command that timed
 * out, before it sends the next one.
 */
#define BLE_BR_HFP_HF_TEST_CMD_LATE_TIMEOUT_MS 2000

/* How long the audio gateway takes to set up the audio it agreed to. */
#define BLE_BR_HFP_HF_TEST_AUDIO_TIMEOUT_MS 10000

/* The features of the host with wide band speech and a controller that has
 * EDR eSCO: CLI presentation, remote volume control, codec negotiation and
 * eSCO S4 settings; echo cancelling and noise reduction if enabled.
 */
#if MYNEWT_VAL(BLE_BREDR_HFP_HF_ECNR)
#define BLE_BR_HFP_HF_TEST_BRSF_WBS "AT+BRSF=661\r"
#else
#define BLE_BR_HFP_HF_TEST_BRSF_WBS "AT+BRSF=660\r"
#endif

#define BLE_BR_HFP_HF_TEST_SCO_HANDLE 0x0101

/* Packet types of a synchronous connection that may not be used: the EDR
 * ones, or all of them but 2-EV3.
 */
#define BLE_BR_HFP_HF_TEST_PKT_NO_EDR_BUT_2EV3                                \
    (BLE_HCI_SYNCH_PKT_NO_3EV3 | BLE_HCI_SYNCH_PKT_NO_2EV5 | BLE_HCI_SYNCH_PKT_NO_3EV5)
#define BLE_BR_HFP_HF_TEST_PKT_NO_EDR                                         \
    (BLE_HCI_SYNCH_PKT_NO_2EV3 | BLE_BR_HFP_HF_TEST_PKT_NO_EDR_BUT_2EV3)

static const uint8_t ble_br_hfp_hf_test_addr[BLE_DEV_ADDR_LEN] = {
    0x01, 0x02, 0x03, 0x04, 0x05, 0x06,
};

/* A second audio gateway, on connection 3. */
static const uint8_t ble_br_hfp_hf_test_addr2[BLE_DEV_ADDR_LEN] = {
    0x11, 0x12, 0x13, 0x14, 0x15, 0x16,
};

/* LMP features of the controller: SCO links with HV3 packets, transparent
 * synchronous data, eSCO links and LE, with the EDR eSCO 2 Mbps mode or
 * without it; the former without transparent synchronous data; and SCO and
 * eSCO links with nothing else.
 */
static const uint8_t ble_br_hfp_hf_test_features_edr[8] = {
    0x00, 0x28, 0x08, 0x80, 0x40, 0x20, 0x00, 0x00,
};

static const uint8_t ble_br_hfp_hf_test_features_no_edr[8] = {
    0x00, 0x28, 0x08, 0x80, 0x40, 0x00, 0x00, 0x00,
};

static const uint8_t ble_br_hfp_hf_test_features_no_transp[8] = {
    0x00, 0x28, 0x00, 0x80, 0x40, 0x20, 0x00, 0x00,
};

/* SCO links with transparent synchronous data, and no eSCO links. */
static const uint8_t ble_br_hfp_hf_test_features_no_esco[8] = {
    0x00, 0x28, 0x08, 0x00, 0x40, 0x00, 0x00, 0x00,
};

static const uint8_t ble_br_hfp_hf_test_features_min[8] = {
    0x00, 0x08, 0x00, 0x80, 0x40, 0x00, 0x00, 0x00,
};

/* How the host accepts the audio connection of the audio gateway: any
 * latency and retransmission effort, and the packet types of the link the
 * controller has.  An eSCO link with EV3 and 2-EV3 or with EV3 only, and a
 * SCO link with HV1 and HV3.
 */
static const struct ble_br_sco_params ble_br_hfp_hf_test_params_esco = {
    .voice_setting = BLE_HCI_VOICE_SETTING_PCM16_CVSD,
    .max_latency = BLE_HCI_SYNCH_LATENCY_DONT_CARE,
    .retrans_effort = BLE_HCI_SYNCH_RETRANS_DONT_CARE,
    .pkt_type = BLE_HCI_SYNCH_PKT_EV3 | BLE_BR_HFP_HF_TEST_PKT_NO_EDR_BUT_2EV3,
};

static const struct ble_br_sco_params ble_br_hfp_hf_test_params_esco_no_edr = {
    .voice_setting = BLE_HCI_VOICE_SETTING_PCM16_CVSD,
    .max_latency = BLE_HCI_SYNCH_LATENCY_DONT_CARE,
    .retrans_effort = BLE_HCI_SYNCH_RETRANS_DONT_CARE,
    .pkt_type = BLE_HCI_SYNCH_PKT_EV3 | BLE_BR_HFP_HF_TEST_PKT_NO_EDR,
};

static const struct ble_br_sco_params ble_br_hfp_hf_test_params_sco = {
    .voice_setting = BLE_HCI_VOICE_SETTING_PCM16_CVSD,
    .max_latency = BLE_HCI_SYNCH_LATENCY_DONT_CARE,
    .retrans_effort = BLE_HCI_SYNCH_RETRANS_DONT_CARE,
    .pkt_type = BLE_HCI_SYNCH_PKT_HV1 | BLE_HCI_SYNCH_PKT_HV3 | BLE_BR_HFP_HF_TEST_PKT_NO_EDR,
};

#if MYNEWT_VAL(BLE_BREDR_HFP_HF_WBS)
/* The same for mSBC: transparent data. */
static const struct ble_br_sco_params ble_br_hfp_hf_test_params_msbc = {
    .voice_setting = BLE_HCI_VOICE_SETTING_PCM16_TRANSPARENT,
    .max_latency = BLE_HCI_SYNCH_LATENCY_DONT_CARE,
    .retrans_effort = BLE_HCI_SYNCH_RETRANS_DONT_CARE,
    .pkt_type = BLE_HCI_SYNCH_PKT_EV3 | BLE_BR_HFP_HF_TEST_PKT_NO_EDR_BUT_2EV3,
};

static const struct ble_br_sco_params ble_br_hfp_hf_test_params_msbc_no_edr = {
    .voice_setting = BLE_HCI_VOICE_SETTING_PCM16_TRANSPARENT,
    .max_latency = BLE_HCI_SYNCH_LATENCY_DONT_CARE,
    .retrans_effort = BLE_HCI_SYNCH_RETRANS_DONT_CARE,
    .pkt_type = BLE_HCI_SYNCH_PKT_EV3 | BLE_BR_HFP_HF_TEST_PKT_NO_EDR,
};

static const struct ble_br_sco_params ble_br_hfp_hf_test_params_msbc_sco = {
    .voice_setting = BLE_HCI_VOICE_SETTING_PCM16_TRANSPARENT,
    .max_latency = BLE_HCI_SYNCH_LATENCY_DONT_CARE,
    .retrans_effort = BLE_HCI_SYNCH_RETRANS_DONT_CARE,
    .pkt_type = BLE_HCI_SYNCH_PKT_HV1 | BLE_HCI_SYNCH_PKT_HV3 | BLE_BR_HFP_HF_TEST_PKT_NO_EDR,
};
#endif

/* The indicators of the audio gateway, which take more than a frame. */
static const char ble_br_hfp_hf_test_cind1[] =
    "\r\n+CIND: (\"service\",(0,1)),(\"call\",(0,1)),(\"callsetup\",(0-3)),"
    "(\"callheld\",(0-2)),(\"sig";
static const char ble_br_hfp_hf_test_cind2[] =
    "nal\",(0-5)),(\"roam\",(0,1)),(\"battchg\",(0-5))\r\n";

static struct ble_br_hfp_hf_event ble_br_hfp_hf_test_events[BLE_BR_HFP_HF_TEST_EVENT_MAX];
static int ble_br_hfp_hf_test_event_head;
static int ble_br_hfp_hf_test_event_tail;
static int ble_br_hfp_hf_test_cb_arg;
/* What the application does as it is told an event, if anything. */
static void (*ble_br_hfp_hf_test_cb_hook)(const struct ble_br_hfp_hf_event *event);
/* Results of what the application did from the callback. */
static int ble_br_hfp_hf_test_hook_cnt;
static int ble_br_hfp_hf_test_hook_rcs[4];

/* The audio gateway the peer is: the one of connection 2, unless a test
 * selects the second one.
 */
static uint16_t ble_br_hfp_hf_test_conn_handle;
static const uint8_t *ble_br_hfp_hf_test_peer_addr;

static struct ble_br_test_util_chan ble_br_hfp_hf_test_chan;
static uint8_t ble_br_hfp_hf_test_dlci;
/* C/R bit of the frames the host sends on the link. */
static uint8_t ble_br_hfp_hf_test_cr;
static int ble_br_hfp_hf_test_rx_cnt;

/* The link of the audio gateway that is not selected. */
static struct ble_br_test_util_chan ble_br_hfp_hf_test_other_chan;
static uint8_t ble_br_hfp_hf_test_other_dlci;
static uint8_t ble_br_hfp_hf_test_other_cr;
static int ble_br_hfp_hf_test_other_rx_cnt;
/* Whether the controller has the EDR eSCO 2 Mbps mode. */
static int ble_br_hfp_hf_test_edr;
/* The codecs the host tells the audio gateway: mSBC needs a controller with
 * eSCO links and transparent synchronous data.
 */
static const char *ble_br_hfp_hf_test_bac;
static uint16_t ble_br_hfp_hf_test_sdp_tid;
/* Gains the application set, which the audio gateway is told as the
 * connection comes up; negative if it set none.
 */
static int ble_br_hfp_hf_test_spk_gain;
static int ble_br_hfp_hf_test_mic_gain;
/* Whether the audio gateway told the values of its indicators as the
 * connection was set up: the application is told them once it is up.
 */
static int ble_br_hfp_hf_test_ind_held;

static void
ble_br_hfp_hf_test_cb(const struct ble_br_hfp_hf_event *event, void *arg)
{
    TEST_ASSERT(arg == &ble_br_hfp_hf_test_cb_arg);
    TEST_ASSERT_FATAL(ble_br_hfp_hf_test_event_tail < BLE_BR_HFP_HF_TEST_EVENT_MAX);

    ble_br_hfp_hf_test_events[ble_br_hfp_hf_test_event_tail++] = *event;

    if (ble_br_hfp_hf_test_cb_hook != NULL) {
        ble_br_hfp_hf_test_cb_hook(event);
    }
}

/**
 * Retrieves the oldest event the application has not looked at yet; all of
 * them are expected to be for the connection of the audio gateway that is
 * selected.
 */
static const struct ble_br_hfp_hf_event *
ble_br_hfp_hf_test_util_event_next(void)
{
    const struct ble_br_hfp_hf_event *event;

    TEST_ASSERT_FATAL(ble_br_hfp_hf_test_event_head < ble_br_hfp_hf_test_event_tail);

    event = &ble_br_hfp_hf_test_events[ble_br_hfp_hf_test_event_head++];
    TEST_ASSERT(event->conn_handle == ble_br_hfp_hf_test_conn_handle);

    return event;
}

static void
ble_br_hfp_hf_test_util_verify_no_event(void)
{
    TEST_ASSERT(ble_br_hfp_hf_test_event_head == ble_br_hfp_hf_test_event_tail);
}

static void
ble_br_hfp_hf_test_util_verify_event(uint8_t type)
{
    const struct ble_br_hfp_hf_event *event;

    event = ble_br_hfp_hf_test_util_event_next();
    TEST_ASSERT(event->type == type);
}

static void
ble_br_hfp_hf_test_util_verify_connect(int status)
{
    const struct ble_br_hfp_hf_event *event;

    event = ble_br_hfp_hf_test_util_event_next();
    TEST_ASSERT(event->type == BLE_BR_HFP_HF_EVENT_CONNECT);
    TEST_ASSERT(event->connect.status == status);
}

static void
ble_br_hfp_hf_test_util_verify_indicator(uint8_t id, uint8_t value)
{
    const struct ble_br_hfp_hf_event *event;

    event = ble_br_hfp_hf_test_util_event_next();
    TEST_ASSERT(event->type == BLE_BR_HFP_HF_EVENT_INDICATOR);
    TEST_ASSERT(event->indicator.id == id);
    TEST_ASSERT(event->indicator.value == value);
}

static void
ble_br_hfp_hf_test_util_verify_cmd_complete(int status)
{
    const struct ble_br_hfp_hf_event *event;

    event = ble_br_hfp_hf_test_util_event_next();
    TEST_ASSERT(event->type == BLE_BR_HFP_HF_EVENT_CMD_COMPLETE);
    TEST_ASSERT(event->cmd_complete.status == status);
    TEST_ASSERT(!event->cmd_complete.has_cme_error);
}

/**
 * Verifies the application was told the service level connection is up,
 * and then the values the indicators got as it was set up, if any.
 */
static void
ble_br_hfp_hf_test_util_verify_connected(void)
{
    ble_br_hfp_hf_test_util_verify_connect(0);

    if (ble_br_hfp_hf_test_ind_held) {
        ble_br_hfp_hf_test_ind_held = 0;
        ble_br_hfp_hf_test_util_verify_indicator(BLE_BR_HFP_HF_IND_SERVICE, 1);
        ble_br_hfp_hf_test_util_verify_indicator(BLE_BR_HFP_HF_IND_CALL, 0);
        ble_br_hfp_hf_test_util_verify_indicator(BLE_BR_HFP_HF_IND_CALLSETUP, 0);
        ble_br_hfp_hf_test_util_verify_indicator(BLE_BR_HFP_HF_IND_CALLHELD, 0);
        ble_br_hfp_hf_test_util_verify_indicator(BLE_BR_HFP_HF_IND_SIGNAL, 4);
        ble_br_hfp_hf_test_util_verify_indicator(BLE_BR_HFP_HF_IND_ROAM, 0);
        ble_br_hfp_hf_test_util_verify_indicator(BLE_BR_HFP_HF_IND_BATTCHG, 5);
    }
}

/**
 * Verifies the application was told the result of a command of its.
 *
 * @param cmd                   Which command, an enum ble_br_hfp_hf_cmd.
 */
static void
ble_br_hfp_hf_test_util_verify_cmd(uint8_t cmd, int status)
{
    const struct ble_br_hfp_hf_event *event;

    event = ble_br_hfp_hf_test_util_event_next();
    TEST_ASSERT(event->type == BLE_BR_HFP_HF_EVENT_CMD_COMPLETE);
    TEST_ASSERT(event->cmd_complete.cmd == cmd);
    TEST_ASSERT(event->cmd_complete.status == status);
}

static void
ble_br_hfp_hf_test_util_verify_inband_ring(int enabled)
{
    const struct ble_br_hfp_hf_event *event;

    event = ble_br_hfp_hf_test_util_event_next();
    TEST_ASSERT(event->type == BLE_BR_HFP_HF_EVENT_INBAND_RING);
    TEST_ASSERT(event->inband_ring.enabled == enabled);
}

static void
ble_br_hfp_hf_test_util_verify_clip(const char *number, uint8_t type)
{
    const struct ble_br_hfp_hf_event *event;

    event = ble_br_hfp_hf_test_util_event_next();
    TEST_ASSERT(event->type == BLE_BR_HFP_HF_EVENT_CLIP);
    TEST_ASSERT(strcmp(event->clip.number, number) == 0);
    TEST_ASSERT(event->clip.type == type);
}

/**
 * Verifies the application was told the audio connection could not be set
 * up.
 */
static void
ble_br_hfp_hf_test_util_verify_audio_fail(int status)
{
    const struct ble_br_hfp_hf_event *event;

    event = ble_br_hfp_hf_test_util_event_next();
    TEST_ASSERT(event->type == BLE_BR_HFP_HF_EVENT_AUDIO_CONNECT);
    TEST_ASSERT(event->audio_connect.status == status);
    TEST_ASSERT(event->audio_connect.sco_handle == BLE_HS_CONN_HANDLE_NONE);
}

/**
 * Starts the host and the profile, and has the peer connect.
 *
 * @param features              The LMP features of the controller.
 */
static void
ble_br_hfp_hf_test_util_init_features(int encrypted, const uint8_t *features)
{
    int rc;

    /* The EDR eSCO 2 Mbps mode. */
    ble_br_hfp_hf_test_edr = (features[5] & 0x20) != 0;
    if ((features[2] & 0x08) && (features[3] & 0x80)) {
        ble_br_hfp_hf_test_bac = "AT+BAC=1,2\r";
    } else {
        ble_br_hfp_hf_test_bac = "AT+BAC=1\r";
    }

    ble_hs_test_util_hci_set_bredr_features(features);
    ble_br_test_util_init();
    ble_hs_test_util_hci_set_bredr_features(NULL);

    ble_br_hfp_hf_test_conn_handle = 2;
    ble_br_hfp_hf_test_peer_addr = ble_br_hfp_hf_test_addr;
    ble_br_hfp_hf_test_event_head = 0;
    ble_br_hfp_hf_test_event_tail = 0;
    ble_br_hfp_hf_test_cb_hook = NULL;
    ble_br_hfp_hf_test_hook_cnt = 0;
    ble_br_hfp_hf_test_rx_cnt = 0;
    ble_br_hfp_hf_test_sdp_tid = 0;
    ble_br_hfp_hf_test_spk_gain = -1;
    ble_br_hfp_hf_test_mic_gain = -1;
    ble_br_hfp_hf_test_ind_held = 0;

    /* The service is added to the extended inquiry response. */
    ble_hs_test_util_hci_ack_set(
        ble_hs_hci_util_opcode_join(BLE_HCI_OGF_CTLR_BASEBAND, BLE_HCI_OCF_CB_WR_EIR),
        0);
    rc = ble_br_hfp_hf_init(ble_br_hfp_hf_test_cb, &ble_br_hfp_hf_test_cb_arg);
    TEST_ASSERT_FATAL(rc == 0);
    ble_hs_test_util_hci_out_clear();

    ble_br_test_util_create_conn(2, ble_br_hfp_hf_test_addr, encrypted);
}

static void
ble_br_hfp_hf_test_util_init(int encrypted)
{
    ble_br_hfp_hf_test_util_init_features(encrypted, ble_br_hfp_hf_test_features_edr);
}

/**
 * Receives data from the audio gateway.  The host gives the credits that
 * got used back when two are left.
 */
static void
ble_br_hfp_hf_test_util_rx(const char *str)
{
    uint16_t len;

    ble_br_test_util_rfcomm_rx(
        &ble_br_hfp_hf_test_chan,
        BLE_BR_TEST_UTIL_RFCOMM_ADDR(ble_br_hfp_hf_test_dlci, !ble_br_hfp_hf_test_cr),
        BLE_BR_TEST_UTIL_RFCOMM_UIH, -1, str, strlen(str));

    ble_br_hfp_hf_test_rx_cnt++;
    if (ble_br_hfp_hf_test_rx_cnt % (BLE_BR_TEST_UTIL_RFCOMM_CREDITS -
                                     BLE_BR_TEST_UTIL_RFCOMM_CREDITS_LOW) ==
        0) {
        ble_br_test_util_rfcomm_verify_tx(
            &ble_br_hfp_hf_test_chan,
            BLE_BR_TEST_UTIL_RFCOMM_ADDR(ble_br_hfp_hf_test_dlci, ble_br_hfp_hf_test_cr),
            BLE_BR_TEST_UTIL_RFCOMM_UIH | BLE_BR_TEST_UTIL_RFCOMM_PF,
            BLE_BR_TEST_UTIL_RFCOMM_CREDITS - BLE_BR_TEST_UTIL_RFCOMM_CREDITS_LOW,
            &len);
        TEST_ASSERT(len == 0);
    }
}

/**
 * Verifies the host sent a command to the audio gateway.
 */
static void
ble_br_hfp_hf_test_util_verify_tx(const char *cmd)
{
    const uint8_t *info;
    uint16_t len;

    info = ble_br_test_util_rfcomm_verify_tx(
        &ble_br_hfp_hf_test_chan,
        BLE_BR_TEST_UTIL_RFCOMM_ADDR(ble_br_hfp_hf_test_dlci, ble_br_hfp_hf_test_cr),
        BLE_BR_TEST_UTIL_RFCOMM_UIH, -1, &len);
    TEST_ASSERT_FATAL(len == strlen(cmd));
    TEST_ASSERT(memcmp(info, cmd, len) == 0);
}

/**
 * Verifies the host sent its features: CLI presentation and remote volume
 * control; eSCO S4 settings with a controller that has EDR eSCO; codec
 * negotiation with wide band speech; echo cancelling and noise reduction
 * if enabled.
 */
static void
ble_br_hfp_hf_test_util_verify_tx_brsf(void)
{
    char cmd[32];
    int features;

    features = 0x0004 | 0x0010;
    if (ble_br_hfp_hf_test_edr) {
        features |= 0x0200;
    }
#if MYNEWT_VAL(BLE_BREDR_HFP_HF_WBS)
    features |= 0x0080;
#endif
#if MYNEWT_VAL(BLE_BREDR_HFP_HF_ECNR)
    features |= 0x0001;
#endif

    snprintf(cmd, sizeof cmd, "AT+BRSF=%d\r", features);
    ble_br_hfp_hf_test_util_verify_tx(cmd);
}

/**
 * Has the audio gateway give the host credits to send its commands with.
 */
static void
ble_br_hfp_hf_test_util_rx_credits(uint8_t credits)
{
    ble_br_test_util_rfcomm_rx(
        &ble_br_hfp_hf_test_chan,
        BLE_BR_TEST_UTIL_RFCOMM_ADDR(ble_br_hfp_hf_test_dlci, !ble_br_hfp_hf_test_cr),
        BLE_BR_TEST_UTIL_RFCOMM_UIH | BLE_BR_TEST_UTIL_RFCOMM_PF, credits, NULL, 0);
}

/**
 * Has the audio gateway open a link to the service of the host, which
 * starts to set the service level connection up.
 */
static void
ble_br_hfp_hf_test_util_rx_open(void)
{
    ble_br_hfp_hf_test_dlci = BLE_BR_HFP_HF_TEST_DLCI;
    ble_br_hfp_hf_test_cr = 0;
    ble_br_hfp_hf_test_rx_cnt = 0;

    ble_br_test_util_rfcomm_rx_session(&ble_br_hfp_hf_test_chan,
                                       ble_br_hfp_hf_test_conn_handle);
    ble_br_test_util_rfcomm_rx_open(&ble_br_hfp_hf_test_chan,
                                    ble_br_hfp_hf_test_dlci, 7);
    ble_br_hfp_hf_test_util_rx_credits(100);
}

/**
 * Runs what follows the setup of the service level connection: the
 * application is told and the host sends the commands of its own.
 *
 * @param ag_features           The features of the audio gateway.
 */
static void
ble_br_hfp_hf_test_util_slc_done(int ag_features)
{
    char cmd[32];

    ble_br_hfp_hf_test_util_verify_connected();

    if (ag_features & BLE_BR_HFP_HF_TEST_AG_INBAND) {
        ble_br_hfp_hf_test_util_verify_inband_ring(1);
    }

    /* The number of the caller is asked for. */
    ble_br_hfp_hf_test_util_verify_tx("AT+CLIP=1\r");
    ble_br_hfp_hf_test_util_rx("\r\nOK\r\n");

    /* So are the reasons of the errors, if the audio gateway has them. */
    if (ag_features & BLE_BR_HFP_HF_TEST_AG_EXT_ERR) {
        ble_br_hfp_hf_test_util_verify_tx("AT+CMEE=1\r");
        ble_br_hfp_hf_test_util_rx("\r\nOK\r\n");
    }

    /* The audio gateway is told the gains. */
    if (ble_br_hfp_hf_test_spk_gain >= 0) {
        snprintf(cmd, sizeof cmd, "AT+VGS=%d\r", ble_br_hfp_hf_test_spk_gain);
        ble_br_hfp_hf_test_util_verify_tx(cmd);
        ble_br_hfp_hf_test_util_rx("\r\nOK\r\n");
    }
    if (ble_br_hfp_hf_test_mic_gain >= 0) {
        snprintf(cmd, sizeof cmd, "AT+VGM=%d\r", ble_br_hfp_hf_test_mic_gain);
        ble_br_hfp_hf_test_util_verify_tx(cmd);
        ble_br_hfp_hf_test_util_rx("\r\nOK\r\n");
    }

    ble_br_hfp_hf_test_util_verify_no_event();
    ble_br_test_util_verify_tx_none();
}

/**
 * Runs the part of the service level connection setup that is about the
 * indicators of the audio gateway.
 */
static void
ble_br_hfp_hf_test_util_slc_indicators(void)
{
    /* The indicators of the audio gateway. */
    ble_br_hfp_hf_test_util_verify_tx("AT+CIND=?\r");
    ble_br_hfp_hf_test_util_rx(ble_br_hfp_hf_test_cind1);
    ble_br_hfp_hf_test_util_rx(ble_br_hfp_hf_test_cind2);
    ble_br_hfp_hf_test_util_rx("\r\nOK\r\n");

    /* Their values. */
    ble_br_hfp_hf_test_util_verify_tx("AT+CIND?\r");
    ble_br_hfp_hf_test_util_rx("\r\n+CIND: 1,0,0,0,4,0,5\r\n");
    ble_br_hfp_hf_test_util_rx("\r\nOK\r\n");

    /* The application knows of no connection yet: it is told later. */
    ble_br_hfp_hf_test_util_verify_no_event();
    ble_br_hfp_hf_test_ind_held = 1;

    /* Have the changes of the indicators reported. */
    ble_br_hfp_hf_test_util_verify_tx("AT+CMER=3,0,0,1\r");
    ble_br_hfp_hf_test_util_verify_no_event();
    ble_br_hfp_hf_test_util_rx("\r\nOK\r\n");
}

/**
 * Runs the exchange that sets the service level connection up, from the
 * answer to the features of the host on.
 *
 * @param ag_features           The features of the audio gateway.
 */
static void
ble_br_hfp_hf_test_util_slc_rest(const char *ag_features)
{
    char line[32];

    snprintf(line, sizeof line, "\r\n+BRSF: %s\r\n", ag_features);
    ble_br_hfp_hf_test_util_rx(line);
    ble_br_hfp_hf_test_util_rx("\r\nOK\r\n");

#if MYNEWT_VAL(BLE_BREDR_HFP_HF_WBS)
    /* The codecs of the host, for an audio gateway that negotiates. */
    if (atoi(ag_features) & BLE_BR_HFP_HF_TEST_AG_CODEC_NEG) {
        ble_br_hfp_hf_test_util_verify_tx(ble_br_hfp_hf_test_bac);
        ble_br_hfp_hf_test_util_rx("\r\nOK\r\n");
    }
#endif

    ble_br_hfp_hf_test_util_slc_indicators();

    /* The connection is up. */
    ble_br_hfp_hf_test_util_slc_done(atoi(ag_features));
}

/**
 * Runs the exchange that sets the service level connection up.
 *
 * @param ag_features           The features of the audio gateway.
 */
static void
ble_br_hfp_hf_test_util_slc(const char *ag_features)
{
    ble_br_hfp_hf_test_util_verify_tx_brsf();
    ble_br_hfp_hf_test_util_slc_rest(ag_features);
}

/**
 * Has the audio gateway connect to the host.
 */
static void
ble_br_hfp_hf_test_util_connect(const char *ag_features)
{
    ble_br_hfp_hf_test_util_rx_open();
    ble_br_hfp_hf_test_util_slc(ag_features);
}

/**
 * Verifies the host closed the link to the audio gateway, and the session
 * with it.
 */
static void
ble_br_hfp_hf_test_util_verify_tx_close(void)
{
    uint16_t len;

    ble_br_test_util_rfcomm_verify_tx(
        &ble_br_hfp_hf_test_chan,
        BLE_BR_TEST_UTIL_RFCOMM_ADDR(ble_br_hfp_hf_test_dlci, ble_br_hfp_hf_test_cr),
        BLE_BR_TEST_UTIL_RFCOMM_DISC | BLE_BR_TEST_UTIL_RFCOMM_PF, -1, &len);
    TEST_ASSERT(len == 0);

    ble_br_test_util_l2cap_verify_tx_disconnect(&ble_br_hfp_hf_test_chan);
    ble_br_test_util_verify_tx_none();
}

TEST_CASE_SELF(ble_br_hfp_hf_test_slc)
{
    int rc;

    ble_br_hfp_hf_test_util_init(1);

    /* No connection yet. */
    rc = ble_br_hfp_hf_answer(2);
    TEST_ASSERT(rc == BLE_HS_ENOTCONN);
    rc = ble_br_hfp_hf_disconnect(2);
    TEST_ASSERT(rc == BLE_HS_ENOTCONN);

    ble_br_hfp_hf_test_util_rx_open();

    /* The commands of the application wait for the connection to be up. */
    rc = ble_br_hfp_hf_answer(2);
    TEST_ASSERT(rc == BLE_HS_ENOTCONN);

    ble_br_hfp_hf_test_util_slc(BLE_BR_HFP_HF_TEST_AG_FEAT_S4);

    /* One connection with an audio gateway. */
    rc = ble_br_hfp_hf_connect(2);
    TEST_ASSERT(rc == BLE_HS_EALREADY);

    ble_hs_test_util_assert_mbufs_freed(NULL);
}

TEST_CASE_SELF(ble_br_hfp_hf_test_slc_fail)
{
    int rc;

    ble_br_hfp_hf_test_util_init(1);

    /*** An audio gateway that does not know the feature exchange. */
    ble_br_hfp_hf_test_util_rx_open();

    ble_br_hfp_hf_test_util_verify_tx_brsf();
    ble_br_hfp_hf_test_util_rx("\r\nERROR\r\n");

    ble_br_hfp_hf_test_util_verify_tx("AT+CIND=?\r");
    ble_br_hfp_hf_test_util_verify_no_event();

    /*** We disconnect before the connection is up. */
    rc = ble_br_hfp_hf_disconnect(2);
    TEST_ASSERT(rc == 0);

    ble_br_hfp_hf_test_util_verify_connect(BLE_HS_EDONE);
    ble_br_hfp_hf_test_util_verify_tx_close();

    /*** The audio gateway closes the link before the connection is up. */
    ble_br_hfp_hf_test_util_rx_open();
    ble_br_hfp_hf_test_util_verify_tx_brsf();

    ble_br_test_util_rfcomm_rx(
        &ble_br_hfp_hf_test_chan,
        BLE_BR_TEST_UTIL_RFCOMM_ADDR(ble_br_hfp_hf_test_dlci, 1),
        BLE_BR_TEST_UTIL_RFCOMM_DISC | BLE_BR_TEST_UTIL_RFCOMM_PF, -1, NULL, 0);
    ble_br_test_util_tx_queue_clear();

    ble_br_hfp_hf_test_util_verify_connect(BLE_HS_ENOTCONN);
    ble_br_hfp_hf_test_util_verify_no_event();

    ble_hs_test_util_assert_mbufs_freed(NULL);
}

TEST_CASE_SELF(ble_br_hfp_hf_test_indicators)
{
    ble_br_hfp_hf_test_util_init(1);
    ble_br_hfp_hf_test_util_rx_open();

    ble_br_hfp_hf_test_util_verify_tx_brsf();
    ble_br_hfp_hf_test_util_rx("\r\n+BRSF: 1\r\n\r\nOK\r\n");

    /* The audio gateway has the indicators in an order of its own, one of
     * them unknown.
     */
    ble_br_hfp_hf_test_util_verify_tx("AT+CIND=?\r");
    ble_br_hfp_hf_test_util_rx("\r\n+CIND: (\"battchg\",(0-5)),"
                               "(\"message\",(0,1)),(\"call\",(0,1))\r\n"
                               "\r\nOK\r\n");

    ble_br_hfp_hf_test_util_verify_tx("AT+CIND?\r");
    ble_br_hfp_hf_test_util_rx("\r\n+CIND: 3,1,0\r\n\r\nOK\r\n");
    ble_br_hfp_hf_test_util_verify_no_event();

    /* What the audio gateway tells before the connection is up: a change
     * of an indicator is kept, a ring and its caller are not.
     */
    ble_br_hfp_hf_test_util_verify_tx("AT+CMER=3,0,0,1\r");
    ble_br_hfp_hf_test_util_rx("\r\n+CIEV: 1,4\r\n");
    ble_br_hfp_hf_test_util_rx("\r\nRING\r\n");
    ble_br_hfp_hf_test_util_rx("\r\n+CLIP: \"5551234\",129\r\n");
    ble_br_hfp_hf_test_util_verify_no_event();

    /* The application is told the connection first, then the values the
     * indicators have, in the order of the audio gateway.
     */
    ble_br_hfp_hf_test_util_rx("\r\nOK\r\n");
    ble_br_hfp_hf_test_util_verify_connect(0);
    ble_br_hfp_hf_test_util_verify_indicator(BLE_BR_HFP_HF_IND_BATTCHG, 4);
    ble_br_hfp_hf_test_util_verify_indicator(BLE_BR_HFP_HF_IND_CALL, 0);
    ble_br_hfp_hf_test_util_verify_no_event();
    ble_br_hfp_hf_test_util_verify_tx("AT+CLIP=1\r");
    ble_br_hfp_hf_test_util_rx("\r\nOK\r\n");

    /*** Changes of the indicators. */
    ble_br_hfp_hf_test_util_rx("\r\n+CIEV: 3,1\r\n");
    ble_br_hfp_hf_test_util_verify_indicator(BLE_BR_HFP_HF_IND_CALL, 1);

    ble_br_hfp_hf_test_util_rx("\r\n+CIEV: 1,5\r\n");
    ble_br_hfp_hf_test_util_verify_indicator(BLE_BR_HFP_HF_IND_BATTCHG, 5);

    ble_br_hfp_hf_test_util_rx("\r\n+CIEV:3,0\r\n");
    ble_br_hfp_hf_test_util_verify_indicator(BLE_BR_HFP_HF_IND_CALL, 0);

    /*** Indicators the host does not know, or the audio gateway does not
     * have.
     */
    ble_br_hfp_hf_test_util_rx("\r\n+CIEV: 2,1\r\n");
    ble_br_hfp_hf_test_util_rx("\r\n+CIEV: 4,1\r\n");
    ble_br_hfp_hf_test_util_rx("\r\n+CIEV: 0,1\r\n");
    ble_br_hfp_hf_test_util_rx("\r\n+CIEV: 21,1\r\n");
    ble_br_hfp_hf_test_util_rx("\r\n+CIEV: 300,1\r\n");

    /* Nor is it one the audio gateway has, cut to a byte. */
    ble_br_hfp_hf_test_util_rx("\r\n+CIEV: 257,1\r\n");
    ble_br_hfp_hf_test_util_rx("\r\n+CIEV: 259,1\r\n");
    ble_br_hfp_hf_test_util_rx("\r\n+CIEV: 65539,1\r\n");
    ble_br_hfp_hf_test_util_rx("\r\n+CIEV: -253,1\r\n");

    /*** Values an indicator cannot have. */
    ble_br_hfp_hf_test_util_rx("\r\n+CIEV: 3,256\r\n");
    ble_br_hfp_hf_test_util_rx("\r\n+CIEV: 3,257\r\n");
    ble_br_hfp_hf_test_util_rx("\r\n+CIEV: 3,-1\r\n");
    ble_br_hfp_hf_test_util_verify_no_event();

    ble_br_hfp_hf_test_util_rx("\r\n+CIEV: 3,255\r\n");
    ble_br_hfp_hf_test_util_verify_indicator(BLE_BR_HFP_HF_IND_CALL, 255);

    /*** Malformed reports. */
    ble_br_hfp_hf_test_util_rx("\r\n+CIEV: \r\n");
    ble_br_hfp_hf_test_util_rx("\r\n+CIEV: 3\r\n");
    ble_br_hfp_hf_test_util_rx("\r\n+CIEV: 3,\r\n");
    ble_br_hfp_hf_test_util_rx("\r\n+CIEV: 3,x\r\n");
    ble_br_hfp_hf_test_util_rx("\r\n+CIEV: x,1\r\n");

    ble_br_hfp_hf_test_util_verify_no_event();
    ble_br_test_util_verify_tx_none();
    ble_hs_test_util_assert_mbufs_freed(NULL);
}

TEST_CASE_SELF(ble_br_hfp_hf_test_ring_clip)
{
    const struct ble_br_hfp_hf_event *event;

    ble_br_hfp_hf_test_util_init(1);
    ble_br_hfp_hf_test_util_connect(BLE_BR_HFP_HF_TEST_AG_FEAT_S4);

    /*** An incoming call. */
    ble_br_hfp_hf_test_util_rx("\r\n+CIEV: 3,1\r\n");
    ble_br_hfp_hf_test_util_verify_indicator(BLE_BR_HFP_HF_IND_CALLSETUP, 1);

    ble_br_hfp_hf_test_util_rx("\r\nRING\r\n");
    ble_br_hfp_hf_test_util_verify_event(BLE_BR_HFP_HF_EVENT_RING);

    ble_br_hfp_hf_test_util_rx("\r\n+CLIP: \"+15551234567\",145\r\n");
    ble_br_hfp_hf_test_util_verify_clip("+15551234567",
                                        BLE_BR_HFP_HF_NUMBER_TYPE_INTERNATIONAL);

    /* Both in a frame. */
    ble_br_hfp_hf_test_util_rx("\r\nRING\r\n\r\n+CLIP: \"5551234\",129\r\n");
    ble_br_hfp_hf_test_util_verify_event(BLE_BR_HFP_HF_EVENT_RING);
    ble_br_hfp_hf_test_util_verify_clip("5551234", BLE_BR_HFP_HF_NUMBER_TYPE_UNKNOWN);

    /*** A number that is longer than the host keeps. */
    ble_br_hfp_hf_test_util_rx(
        "\r\n+CLIP: \"0123456789012345678901234567890123456789\",129\r\n");
    event = ble_br_hfp_hf_test_util_event_next();
    TEST_ASSERT(event->type == BLE_BR_HFP_HF_EVENT_CLIP);
    TEST_ASSERT(strlen(event->clip.number) == BLE_BR_HFP_HF_NUMBER_MAX_LEN);
    TEST_ASSERT(strcmp(event->clip.number, "01234567890123456789012345678901") == 0);
    TEST_ASSERT(event->clip.type == BLE_BR_HFP_HF_NUMBER_TYPE_UNKNOWN);

    /*** A number that is withheld or malformed. */
    ble_br_hfp_hf_test_util_rx("\r\n+CLIP: \"\",128\r\n");
    ble_br_hfp_hf_test_util_verify_clip("", 128);

    ble_br_hfp_hf_test_util_rx("\r\n+CLIP: \"5551234\r\n");
    ble_br_hfp_hf_test_util_verify_clip("", BLE_BR_HFP_HF_NUMBER_TYPE_NONE);

    /*** The audio gateway sets the volume of the speaker. */
    ble_br_hfp_hf_test_util_rx("\r\n+VGS: 9\r\n");
    event = ble_br_hfp_hf_test_util_event_next();
    TEST_ASSERT(event->type == BLE_BR_HFP_HF_EVENT_VOLUME);
    TEST_ASSERT(event->volume.gain == 9);

    ble_br_hfp_hf_test_util_rx("\r\n+VGS=15\r\n");
    event = ble_br_hfp_hf_test_util_event_next();
    TEST_ASSERT(event->type == BLE_BR_HFP_HF_EVENT_VOLUME);
    TEST_ASSERT(event->volume.gain == 15);

    /* A gain out of range. */
    ble_br_hfp_hf_test_util_rx("\r\n+VGS: 16\r\n");

    /*** Results the host does not know. */
    ble_br_hfp_hf_test_util_rx("\r\n+CCWA: \"5551234\",129\r\n");
    ble_br_hfp_hf_test_util_rx("\r\n+BTRH: 0\r\n");

    ble_br_hfp_hf_test_util_verify_no_event();
    ble_br_test_util_verify_tx_none();
    ble_hs_test_util_assert_mbufs_freed(NULL);
}

TEST_CASE_SELF(ble_br_hfp_hf_test_cmds)
{
    const struct ble_br_hfp_hf_event *event;
    int rc;
    int i;

    ble_br_hfp_hf_test_util_init(1);
    ble_br_hfp_hf_test_util_connect(BLE_BR_HFP_HF_TEST_AG_FEAT_S4);

    /*** Answer; the audio gateway accepts. */
    rc = ble_br_hfp_hf_answer(2);
    TEST_ASSERT(rc == 0);
    ble_br_hfp_hf_test_util_verify_tx("ATA\r");
    ble_br_hfp_hf_test_util_verify_no_event();

    ble_br_hfp_hf_test_util_rx("\r\nOK\r\n");
    ble_br_hfp_hf_test_util_verify_cmd_complete(0);

    /*** Hang up; the audio gateway refuses. */
    rc = ble_br_hfp_hf_hangup(2);
    TEST_ASSERT(rc == 0);
    ble_br_hfp_hf_test_util_verify_tx("AT+CHUP\r");

    ble_br_hfp_hf_test_util_rx("\r\nERROR\r\n");
    ble_br_hfp_hf_test_util_verify_cmd_complete(BLE_HS_EREJECT);

    /*** Dial; the audio gateway refuses, with a reason. */
    rc = ble_br_hfp_hf_dial(2, "+15551234567");
    TEST_ASSERT(rc == 0);
    ble_br_hfp_hf_test_util_verify_tx("ATD+15551234567;\r");

    ble_br_hfp_hf_test_util_rx("\r\n+CME ERROR: 30\r\n");
    event = ble_br_hfp_hf_test_util_event_next();
    TEST_ASSERT(event->type == BLE_BR_HFP_HF_EVENT_CMD_COMPLETE);
    TEST_ASSERT(event->cmd_complete.status == BLE_HS_EREJECT);
    TEST_ASSERT(event->cmd_complete.has_cme_error);
    TEST_ASSERT(event->cmd_complete.cme_error == 30);

    /*** Volume of the speaker. */
    rc = ble_br_hfp_hf_set_volume(2, 10);
    TEST_ASSERT(rc == 0);
    ble_br_hfp_hf_test_util_verify_tx("AT+VGS=10\r");

    ble_br_hfp_hf_test_util_rx("\r\nOK\r\n");
    ble_br_hfp_hf_test_util_verify_cmd_complete(0);

    /*** Commands that are not sent. */
    rc = ble_br_hfp_hf_answer(3);
    TEST_ASSERT(rc == BLE_HS_ENOTCONN);
    rc = ble_br_hfp_hf_dial(2, "");
    TEST_ASSERT(rc == BLE_HS_EINVAL);
    rc = ble_br_hfp_hf_dial(2, "555 1234");
    TEST_ASSERT(rc == BLE_HS_EINVAL);
    rc = ble_br_hfp_hf_dial(2, "5551234;\rAT+CHUP");
    TEST_ASSERT(rc == BLE_HS_EINVAL);
    rc = ble_br_hfp_hf_dial(2, "012345678901234567890123456789012");
    TEST_ASSERT(rc == BLE_HS_EINVAL);
    rc = ble_br_hfp_hf_set_volume(2, BLE_BR_HFP_HF_VOLUME_MAX + 1);
    TEST_ASSERT(rc == BLE_HS_EINVAL);
    ble_br_test_util_verify_tx_none();

    /* The longest number. */
    rc = ble_br_hfp_hf_dial(2, "01234567890123456789012345678901");
    TEST_ASSERT(rc == 0);
    ble_br_hfp_hf_test_util_verify_tx("ATD01234567890123456789012345678901;\r");
    ble_br_hfp_hf_test_util_rx("\r\nOK\r\n");
    ble_br_hfp_hf_test_util_verify_cmd_complete(0);

    /*** A result nothing waits for is ignored. */
    ble_br_hfp_hf_test_util_rx("\r\nOK\r\n");
    ble_br_hfp_hf_test_util_rx("\r\nERROR\r\n");
    ble_br_hfp_hf_test_util_verify_no_event();

    /*** One command at a time: the others wait for their turn. */
    rc = ble_br_hfp_hf_answer(2);
    TEST_ASSERT(rc == 0);
    for (i = 0; i < 4; i++) {
        rc = ble_br_hfp_hf_set_volume(2, i);
        TEST_ASSERT(rc == 0);
    }
    rc = ble_br_hfp_hf_hangup(2);
    TEST_ASSERT(rc == BLE_HS_EBUSY);

    ble_br_hfp_hf_test_util_verify_tx("ATA\r");
    ble_br_test_util_verify_tx_none();

    /* Unsolicited results do not complete a command. */
    ble_br_hfp_hf_test_util_rx("\r\n+CIEV: 2,1\r\n");
    ble_br_hfp_hf_test_util_verify_indicator(BLE_BR_HFP_HF_IND_CALL, 1);
    ble_br_test_util_verify_tx_none();

    ble_br_hfp_hf_test_util_rx("\r\nOK\r\n");
    ble_br_hfp_hf_test_util_verify_cmd_complete(0);
    ble_br_hfp_hf_test_util_verify_tx("AT+VGS=0\r");
    ble_br_test_util_verify_tx_none();

    ble_br_hfp_hf_test_util_rx("\r\nERROR\r\n");
    ble_br_hfp_hf_test_util_verify_cmd_complete(BLE_HS_EREJECT);
    ble_br_hfp_hf_test_util_verify_tx("AT+VGS=1\r");

    /* There is room for a command again. */
    rc = ble_br_hfp_hf_hangup(2);
    TEST_ASSERT(rc == 0);

    ble_br_hfp_hf_test_util_rx("\r\nOK\r\n");
    ble_br_hfp_hf_test_util_verify_cmd_complete(0);
    ble_br_hfp_hf_test_util_verify_tx("AT+VGS=2\r");

    ble_br_hfp_hf_test_util_rx("\r\nOK\r\n");
    ble_br_hfp_hf_test_util_verify_cmd_complete(0);
    ble_br_hfp_hf_test_util_verify_tx("AT+VGS=3\r");

    ble_br_hfp_hf_test_util_rx("\r\nOK\r\n");
    ble_br_hfp_hf_test_util_verify_cmd_complete(0);
    ble_br_hfp_hf_test_util_verify_tx("AT+CHUP\r");

    ble_br_hfp_hf_test_util_rx("\r\nOK\r\n");
    ble_br_hfp_hf_test_util_verify_cmd_complete(0);

    ble_br_hfp_hf_test_util_verify_no_event();
    ble_br_test_util_verify_tx_none();
    ble_hs_test_util_assert_mbufs_freed(NULL);
}

TEST_CASE_SELF(ble_br_hfp_hf_test_cmd_timeout)
{
    int32_t ticks_from_now;
    int32_t timeout_ticks;
    int32_t late_ticks;
    int rc;

    ble_br_hfp_hf_test_util_init(1);
    ble_br_hfp_hf_test_util_connect(BLE_BR_HFP_HF_TEST_AG_FEAT_S4);

    timeout_ticks = ble_npl_time_ms_to_ticks32(BLE_BR_HFP_HF_TEST_CMD_TIMEOUT_MS);
    late_ticks = ble_npl_time_ms_to_ticks32(BLE_BR_HFP_HF_TEST_CMD_LATE_TIMEOUT_MS);

    /* Ensure timer is not set. */
    ticks_from_now = ble_br_test_util_time_advance(0);
    TEST_ASSERT(ticks_from_now == BLE_HS_FOREVER);

    /*** The audio gateway answers just in time. */
    rc = ble_br_hfp_hf_answer(2);
    TEST_ASSERT(rc == 0);
    ble_br_hfp_hf_test_util_verify_tx("ATA\r");

    /* Ensure timer will expire in 10 seconds. */
    ticks_from_now = ble_br_test_util_time_advance(0);
    TEST_ASSERT(ticks_from_now == timeout_ticks);

    /* Almost let the timer expire. */
    ticks_from_now = ble_br_test_util_time_advance(timeout_ticks - 1);
    TEST_ASSERT(ticks_from_now == 1);

    ble_br_hfp_hf_test_util_rx("\r\nOK\r\n");
    ble_br_hfp_hf_test_util_verify_cmd_complete(0);

    /* Ensure timer has been stopped. */
    ticks_from_now = ble_br_test_util_time_advance(1);
    TEST_ASSERT(ticks_from_now == BLE_HS_FOREVER);
    ble_br_hfp_hf_test_util_verify_no_event();

    /*** The audio gateway does not answer: the command is over, and the
     * connection stays.
     */
    rc = ble_br_hfp_hf_hangup(2);
    TEST_ASSERT(rc == 0);
    ble_br_hfp_hf_test_util_verify_tx("AT+CHUP\r");

    /* Unsolicited results do not restart the timer. */
    ticks_from_now = ble_br_test_util_time_advance(timeout_ticks - 1);
    TEST_ASSERT(ticks_from_now == 1);
    ble_br_hfp_hf_test_util_rx("\r\nRING\r\n");
    ble_br_hfp_hf_test_util_verify_event(BLE_BR_HFP_HF_EVENT_RING);

    /* Allow the timer to expire; the answer may still come. */
    ticks_from_now = ble_br_test_util_time_advance(1);
    TEST_ASSERT(ticks_from_now == late_ticks);

    ble_br_hfp_hf_test_util_verify_cmd_complete(BLE_HS_ETIMEOUT);
    ble_br_hfp_hf_test_util_verify_no_event();
    ble_br_test_util_verify_tx_none();

    /* The next command waits for it: the answer would be taken as its. */
    rc = ble_br_hfp_hf_answer(2);
    TEST_ASSERT(rc == 0);
    ble_br_test_util_verify_tx_none();

    ticks_from_now = ble_br_test_util_time_advance(late_ticks - 1);
    TEST_ASSERT(ticks_from_now == 1);

    /* The late answer is for nobody. */
    ble_br_hfp_hf_test_util_rx("\r\nERROR\r\n");
    ble_br_hfp_hf_test_util_verify_no_event();
    ble_br_hfp_hf_test_util_verify_tx("ATA\r");

    ticks_from_now = ble_br_test_util_time_advance(0);
    TEST_ASSERT(ticks_from_now == timeout_ticks);

    ble_br_hfp_hf_test_util_rx("\r\nOK\r\n");
    ble_br_hfp_hf_test_util_verify_cmd_complete(0);

    ticks_from_now = ble_br_test_util_time_advance(0);
    TEST_ASSERT(ticks_from_now == BLE_HS_FOREVER);

    /*** The answer never comes: the next command goes after a while. */
    rc = ble_br_hfp_hf_hangup(2);
    TEST_ASSERT(rc == 0);
    ble_br_hfp_hf_test_util_verify_tx("AT+CHUP\r");
    rc = ble_br_hfp_hf_answer(2);
    TEST_ASSERT(rc == 0);

    ticks_from_now = ble_br_test_util_time_advance(timeout_ticks);
    TEST_ASSERT(ticks_from_now == late_ticks);
    ble_br_hfp_hf_test_util_verify_cmd_complete(BLE_HS_ETIMEOUT);
    ble_br_test_util_verify_tx_none();

    ticks_from_now = ble_br_test_util_time_advance(late_ticks);
    TEST_ASSERT(ticks_from_now == timeout_ticks);
    ble_br_hfp_hf_test_util_verify_no_event();
    ble_br_hfp_hf_test_util_verify_tx("ATA\r");

    /* That one times out as well, with nothing after it. */
    ticks_from_now = ble_br_test_util_time_advance(timeout_ticks);
    TEST_ASSERT(ticks_from_now == late_ticks);
    ble_br_hfp_hf_test_util_verify_cmd_complete(BLE_HS_ETIMEOUT);

    ticks_from_now = ble_br_test_util_time_advance(late_ticks);
    TEST_ASSERT(ticks_from_now == BLE_HS_FOREVER);
    ble_br_hfp_hf_test_util_verify_no_event();
    ble_br_test_util_verify_tx_none();

    /* An answer that comes later still is ignored. */
    ble_br_hfp_hf_test_util_rx("\r\nOK\r\n");
    ble_br_hfp_hf_test_util_verify_no_event();

    rc = ble_br_hfp_hf_disconnect(2);
    TEST_ASSERT(rc == 0);
    ble_br_hfp_hf_test_util_verify_event(BLE_BR_HFP_HF_EVENT_DISCONNECT);
    ble_br_hfp_hf_test_util_verify_tx_close();

    /*** A command of the host itself does not get answered. */
    ble_br_hfp_hf_test_util_rx_open();
    ble_br_hfp_hf_test_util_verify_tx_brsf();
    ble_br_hfp_hf_test_util_rx("\r\n+BRSF: 2305\r\n\r\nOK\r\n");
    ble_br_hfp_hf_test_util_verify_tx("AT+CIND=?\r");
    ble_br_hfp_hf_test_util_rx("\r\nOK\r\n");
    ble_br_hfp_hf_test_util_verify_tx("AT+CIND?\r");
    ble_br_hfp_hf_test_util_rx("\r\nOK\r\n");
    ble_br_hfp_hf_test_util_verify_tx("AT+CMER=3,0,0,1\r");
    ble_br_hfp_hf_test_util_rx("\r\nOK\r\n");
    ble_br_hfp_hf_test_util_verify_connect(0);
    ble_br_hfp_hf_test_util_verify_tx("AT+CLIP=1\r");

    rc = ble_br_hfp_hf_answer(2);
    TEST_ASSERT(rc == 0);

    /* Nobody is told, and the commands after it wait. */
    ticks_from_now = ble_br_test_util_time_advance(timeout_ticks);
    TEST_ASSERT(ticks_from_now == late_ticks);
    ble_br_hfp_hf_test_util_verify_no_event();
    ble_br_test_util_verify_tx_none();

    ble_br_hfp_hf_test_util_rx("\r\nOK\r\n");
    ble_br_hfp_hf_test_util_verify_tx("AT+CMEE=1\r");
    ble_br_hfp_hf_test_util_rx("\r\nOK\r\n");
    ble_br_hfp_hf_test_util_verify_tx("ATA\r");
    ble_br_hfp_hf_test_util_rx("\r\nOK\r\n");
    ble_br_hfp_hf_test_util_verify_cmd_complete(0);

    rc = ble_br_hfp_hf_disconnect(2);
    TEST_ASSERT(rc == 0);
    ble_br_hfp_hf_test_util_verify_event(BLE_BR_HFP_HF_EVENT_DISCONNECT);
    ble_br_hfp_hf_test_util_verify_tx_close();

    /*** The audio gateway stops to answer as the connection is set up. */
    ble_br_hfp_hf_test_util_rx_open();
    ble_br_hfp_hf_test_util_verify_tx_brsf();
    ble_br_hfp_hf_test_util_rx("\r\n+BRSF: 1\r\n\r\nOK\r\n");
    ble_br_hfp_hf_test_util_verify_tx("AT+CIND=?\r");

    ticks_from_now = ble_br_test_util_time_advance(0);
    TEST_ASSERT(ticks_from_now == timeout_ticks);

    ticks_from_now = ble_br_test_util_time_advance(timeout_ticks);
    TEST_ASSERT(ticks_from_now == BLE_HS_FOREVER);

    ble_br_hfp_hf_test_util_verify_connect(BLE_HS_ETIMEOUT);
    ble_br_hfp_hf_test_util_verify_no_event();
    ble_br_hfp_hf_test_util_verify_tx_close();

    ble_hs_test_util_assert_mbufs_freed(NULL);
}

TEST_CASE_SELF(ble_br_hfp_hf_test_fragmented)
{
    char filler[101];
    int rc;
    int i;

    ble_br_hfp_hf_test_util_init(1);

    /*** The responses of the connection setup, cut at odd places. */
    ble_br_hfp_hf_test_util_rx_open();

    ble_br_hfp_hf_test_util_verify_tx_brsf();
    ble_br_hfp_hf_test_util_rx("\r\n+BR");
    ble_br_hfp_hf_test_util_rx("SF: 20");
    ble_br_hfp_hf_test_util_rx("49\r\n\r");
    ble_br_test_util_verify_tx_none();
    ble_br_hfp_hf_test_util_rx("\nO");
    ble_br_test_util_verify_tx_none();
    ble_br_hfp_hf_test_util_rx("K\r");

    ble_br_hfp_hf_test_util_verify_tx("AT+CIND=?\r");
    ble_br_hfp_hf_test_util_rx("\n\r\n+CIND: (\"service\",(0,1)),(\"ca");
    ble_br_hfp_hf_test_util_rx("ll\",(0,1)),(\"callsetup\",(0-3))");
    ble_br_hfp_hf_test_util_rx("\r\n\r\nOK\r\n");

    ble_br_hfp_hf_test_util_verify_tx("AT+CIND?\r");
    ble_br_hfp_hf_test_util_rx("\r\n+CIND: 1,");
    ble_br_hfp_hf_test_util_verify_no_event();
    ble_br_hfp_hf_test_util_rx("1,2\r\n\r\nOK\r\n");

    ble_br_hfp_hf_test_util_verify_tx("AT+CMER=3,0,0,1\r");
    ble_br_hfp_hf_test_util_rx("\r\nOK");
    ble_br_hfp_hf_test_util_verify_no_event();
    ble_br_hfp_hf_test_util_rx("\r\n");

    ble_br_hfp_hf_test_util_verify_connect(0);
    ble_br_hfp_hf_test_util_verify_indicator(BLE_BR_HFP_HF_IND_SERVICE, 1);
    ble_br_hfp_hf_test_util_verify_indicator(BLE_BR_HFP_HF_IND_CALL, 1);
    ble_br_hfp_hf_test_util_verify_indicator(BLE_BR_HFP_HF_IND_CALLSETUP, 2);
    ble_br_hfp_hf_test_util_verify_tx("AT+CLIP=1\r");
    ble_br_hfp_hf_test_util_rx("\r\nOK\r\n");

    /*** An unsolicited result in two frames. */
    ble_br_hfp_hf_test_util_rx("\r\n+CIEV: ");
    ble_br_hfp_hf_test_util_verify_no_event();
    ble_br_hfp_hf_test_util_rx("2,0\r\n");
    ble_br_hfp_hf_test_util_verify_indicator(BLE_BR_HFP_HF_IND_CALL, 0);

    /*** The result of a command in two frames. */
    rc = ble_br_hfp_hf_answer(2);
    TEST_ASSERT(rc == 0);
    ble_br_hfp_hf_test_util_verify_tx("ATA\r");

    ble_br_hfp_hf_test_util_rx("\r\nERR");
    ble_br_hfp_hf_test_util_verify_no_event();
    ble_br_hfp_hf_test_util_rx("OR\r\n");
    ble_br_hfp_hf_test_util_verify_cmd_complete(BLE_HS_EREJECT);

    /*** Three results in a frame, the last one unfinished. */
    ble_br_hfp_hf_test_util_rx("\r\nRING\r\n\r\n+CIEV: 2,1\r\n\r\n+VGS");
    ble_br_hfp_hf_test_util_verify_event(BLE_BR_HFP_HF_EVENT_RING);
    ble_br_hfp_hf_test_util_verify_indicator(BLE_BR_HFP_HF_IND_CALL, 1);
    ble_br_hfp_hf_test_util_verify_no_event();

    ble_br_hfp_hf_test_util_rx(": 7\r\n");
    ble_br_hfp_hf_test_util_verify_event(BLE_BR_HFP_HF_EVENT_VOLUME);

    /*** A line that is longer than the host keeps. */
    memset(filler, 'A', sizeof filler - 1);
    filler[sizeof filler - 1] = '\0';

    ble_br_hfp_hf_test_util_rx("\r\n");
    for (i = 0; i < 4; i++) {
        ble_br_hfp_hf_test_util_rx(filler);
    }
    ble_br_hfp_hf_test_util_rx("\r\n\r\nRING\r\n");
    ble_br_hfp_hf_test_util_verify_event(BLE_BR_HFP_HF_EVENT_RING);

    ble_br_hfp_hf_test_util_verify_no_event();
    ble_br_test_util_verify_tx_none();
    ble_hs_test_util_assert_mbufs_freed(NULL);
}

TEST_CASE_SELF(ble_br_hfp_hf_test_disconnect)
{
    int rc;

    ble_br_hfp_hf_test_util_init(1);

    /*** We disconnect. */
    ble_br_hfp_hf_test_util_connect(BLE_BR_HFP_HF_TEST_AG_FEAT_S4);

    rc = ble_br_hfp_hf_disconnect(3);
    TEST_ASSERT(rc == BLE_HS_ENOTCONN);

    rc = ble_br_hfp_hf_disconnect(2);
    TEST_ASSERT(rc == 0);
    ble_br_hfp_hf_test_util_verify_event(BLE_BR_HFP_HF_EVENT_DISCONNECT);
    ble_br_hfp_hf_test_util_verify_tx_close();

    rc = ble_br_hfp_hf_disconnect(2);
    TEST_ASSERT(rc == BLE_HS_ENOTCONN);

    /*** The audio gateway closes the link; a command waits for its
     * result.
     */
    ble_br_hfp_hf_test_util_connect(BLE_BR_HFP_HF_TEST_AG_FEAT_S4);

    rc = ble_br_hfp_hf_answer(2);
    TEST_ASSERT(rc == 0);
    ble_br_hfp_hf_test_util_verify_tx("ATA\r");

    ble_br_test_util_rfcomm_rx(
        &ble_br_hfp_hf_test_chan,
        BLE_BR_TEST_UTIL_RFCOMM_ADDR(ble_br_hfp_hf_test_dlci, 1),
        BLE_BR_TEST_UTIL_RFCOMM_DISC | BLE_BR_TEST_UTIL_RFCOMM_PF, -1, NULL, 0);
    ble_br_test_util_tx_queue_clear();

    ble_br_hfp_hf_test_util_verify_event(BLE_BR_HFP_HF_EVENT_DISCONNECT);
    ble_br_hfp_hf_test_util_verify_no_event();

    /* Nothing is left to time out. */
    TEST_ASSERT(ble_br_test_util_time_advance(ble_npl_time_ms_to_ticks32(
                    BLE_BR_HFP_HF_TEST_CMD_TIMEOUT_MS)) == BLE_HS_FOREVER);
    ble_br_hfp_hf_test_util_verify_no_event();

    /*** The connection is lost. */
    ble_hs_test_util_hci_rx_disconn_complete_event(2, 0, BLE_ERR_CONN_SPVN_TMO);
    ble_br_test_util_tx_queue_clear();
    ble_br_test_util_gap_event_next();
    ble_br_test_util_create_conn(2, ble_br_hfp_hf_test_addr, 1);

    ble_br_hfp_hf_test_util_connect(BLE_BR_HFP_HF_TEST_AG_FEAT_S4);

    ble_hs_test_util_hci_rx_disconn_complete_event(2, 0, BLE_ERR_CONN_SPVN_TMO);
    ble_br_hfp_hf_test_util_verify_event(BLE_BR_HFP_HF_EVENT_DISCONNECT);
    ble_br_hfp_hf_test_util_verify_no_event();

    rc = ble_br_hfp_hf_answer(2);
    TEST_ASSERT(rc == BLE_HS_ENOTCONN);

    ble_br_test_util_verify_tx_none();
    ble_hs_test_util_assert_mbufs_freed(NULL);
}

/**
 * Has the server of the peer tell where its audio gateway service is.
 *
 * @param channel               The RFCOMM channel; 0 for no such service.
 */
static void
ble_br_hfp_hf_test_util_sdp(uint8_t channel)
{
    /* A search for the protocols of the audio gateway service. */
    uint8_t exp_req[] = { 0x06, 0x00, 0x01, 0x00, 0x0d, 0x35, 0x03, 0x19, 0x11,
                          0x1f, 0x00, 0xa0, 0x35, 0x03, 0x09, 0x00, 0x04, 0x00 };
    /* L2CAP, and RFCOMM with its server channel, which is filled in. */
    uint8_t rsp[] = {
        0x07, 0x00, 0x01, 0x00, 0x18, 0x00, 0x15, 0x35, 0x13, 0x35,
        0x11, 0x09, 0x00, 0x04, 0x35, 0x0c, 0x35, 0x03, 0x19, 0x01,
        0x00, 0x35, 0x05, 0x19, 0x00, 0x03, 0x08, 0x00, 0x00,
    };
    uint8_t rsp_none[] = {
        0x07, 0x00, 0x01, 0x00, 0x05, 0x00, 0x02, 0x35, 0x00, 0x00,
    };
    struct ble_br_test_util_chan chan;

    /* Each request of the client has a transaction ID of its own. */
    ble_br_hfp_hf_test_sdp_tid++;
    put_be16(exp_req + 1, ble_br_hfp_hf_test_sdp_tid);
    put_be16(rsp + 1, ble_br_hfp_hf_test_sdp_tid);
    rsp[sizeof rsp - 2] = channel;
    put_be16(rsp_none + 1, ble_br_hfp_hf_test_sdp_tid);

    ble_br_test_util_l2cap_rx_connect_rsp(&chan, 2, BLE_BR_L2CAP_PSM_SDP, 0x0070);
    ble_br_test_util_verify_tx_l2cap(2, chan.peer_cid, exp_req, sizeof exp_req);

    if (channel != 0) {
        ble_br_test_util_rx_l2cap(2, chan.our_cid, rsp, sizeof rsp);
    } else {
        ble_br_test_util_rx_l2cap(2, chan.our_cid, rsp_none, sizeof rsp_none);
    }

    ble_br_test_util_l2cap_verify_tx_disconnect(&chan);
}

TEST_CASE_SELF(ble_br_hfp_hf_test_outgoing)
{
    const struct ble_br_gap_event *gap_event;
    struct ble_hci_ev_auth_cmp auth_cmp;
    uint8_t param_len;
    uint8_t *param;
    int rc;

    /* A connection that is not encrypted. */
    ble_br_hfp_hf_test_util_init(0);

    rc = ble_br_hfp_hf_connect(3);
    TEST_ASSERT(rc == BLE_HS_ENOTCONN);

    /*** The link gets authenticated and encrypted first. */
    ble_br_test_util_ack_set(BLE_HCI_OCF_AUTH_REQUESTED, 0);
    rc = ble_br_hfp_hf_connect(2);
    TEST_ASSERT_FATAL(rc == 0);

    param = ble_hs_test_util_hci_verify_tx(BLE_HCI_OGF_LINK_CTRL,
                                           BLE_HCI_OCF_AUTH_REQUESTED, &param_len);
    TEST_ASSERT(param_len == 2);
    TEST_ASSERT(get_le16(param) == 2);
    ble_br_test_util_verify_tx_none();

    rc = ble_br_hfp_hf_connect(2);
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
    TEST_ASSERT(gap_event->enc_change.encrypted);

    /*** The service of the audio gateway is searched for. */
    ble_br_hfp_hf_test_util_sdp(BLE_BR_HFP_HF_TEST_AG_CHANNEL);

    /*** The host starts a session and opens a link to the service. */
    ble_br_hfp_hf_test_dlci = BLE_BR_HFP_HF_TEST_AG_DLCI;
    ble_br_hfp_hf_test_cr = 1;
    ble_br_hfp_hf_test_rx_cnt = 0;

    ble_br_test_util_rfcomm_rx_accept(&ble_br_hfp_hf_test_chan, 2,
                                      BLE_BR_HFP_HF_TEST_AG_DLCI, 7);
    ble_br_hfp_hf_test_util_verify_no_event();

    /*** The service level connection is set up. */
    ble_br_hfp_hf_test_util_rx_credits(100);
    ble_br_hfp_hf_test_util_slc(BLE_BR_HFP_HF_TEST_AG_FEAT_S4);

    rc = ble_br_hfp_hf_answer(2);
    TEST_ASSERT(rc == 0);
    ble_br_hfp_hf_test_util_verify_tx("ATA\r");
    ble_br_hfp_hf_test_util_rx("\r\nOK\r\n");
    ble_br_hfp_hf_test_util_verify_cmd_complete(0);

    /*** We disconnect, and connect again: the link is encrypted. */
    rc = ble_br_hfp_hf_disconnect(2);
    TEST_ASSERT(rc == 0);
    ble_br_hfp_hf_test_util_verify_event(BLE_BR_HFP_HF_EVENT_DISCONNECT);
    ble_br_hfp_hf_test_util_verify_tx_close();

    rc = ble_br_hfp_hf_connect(2);
    TEST_ASSERT_FATAL(rc == 0);
    TEST_ASSERT(ble_hs_test_util_hci_out_first() == NULL);

    /*** The peer has no audio gateway service. */
    ble_br_hfp_hf_test_util_sdp(0);

    ble_br_hfp_hf_test_util_verify_connect(BLE_HS_ENOENT);
    ble_br_hfp_hf_test_util_verify_no_event();
    ble_br_test_util_verify_tx_none();

    /*** The peer refuses the link to its service. */
    rc = ble_br_hfp_hf_connect(2);
    TEST_ASSERT_FATAL(rc == 0);
    ble_br_hfp_hf_test_util_sdp(BLE_BR_HFP_HF_TEST_AG_CHANNEL);

    ble_br_test_util_l2cap_rx_connect_rsp(&ble_br_hfp_hf_test_chan, 2,
                                          BLE_BR_L2CAP_PSM_RFCOMM, 0x0060);
    ble_br_test_util_tx_queue_clear();
    ble_br_test_util_rfcomm_rx(
        &ble_br_hfp_hf_test_chan, BLE_BR_TEST_UTIL_RFCOMM_ADDR(0, 1),
        BLE_BR_TEST_UTIL_RFCOMM_DM | BLE_BR_TEST_UTIL_RFCOMM_PF, -1, NULL, 0);

    ble_br_hfp_hf_test_util_verify_connect(BLE_HS_EREJECT);
    ble_br_hfp_hf_test_util_verify_no_event();
    ble_br_test_util_l2cap_verify_tx_disconnect(&ble_br_hfp_hf_test_chan);

    ble_br_test_util_verify_tx_none();
    ble_hs_test_util_assert_mbufs_freed(NULL);
}

TEST_CASE_SELF(ble_br_hfp_hf_test_outgoing_fail)
{
    const struct ble_br_gap_event *gap_event;
    struct ble_hci_ev_auth_cmp auth_cmp;
    uint8_t param_len;
    int rc;

    ble_br_hfp_hf_test_util_init(0);

    /*** The controller refuses to authenticate the link. */
    ble_br_test_util_ack_set(BLE_HCI_OCF_AUTH_REQUESTED, BLE_ERR_CMD_DISALLOWED);
    rc = ble_br_hfp_hf_connect(2);
    TEST_ASSERT(rc == BLE_HS_HCI_ERR(BLE_ERR_CMD_DISALLOWED));
    ble_hs_test_util_hci_out_clear();
    ble_br_hfp_hf_test_util_verify_no_event();

    /*** The authentication fails. */
    ble_br_test_util_ack_set(BLE_HCI_OCF_AUTH_REQUESTED, 0);
    rc = ble_br_hfp_hf_connect(2);
    TEST_ASSERT_FATAL(rc == 0);
    ble_hs_test_util_hci_verify_tx(BLE_HCI_OGF_LINK_CTRL,
                                   BLE_HCI_OCF_AUTH_REQUESTED, &param_len);

    auth_cmp.status = BLE_ERR_AUTH_FAIL;
    auth_cmp.conn_handle = htole16(2);
    ble_br_test_util_rx_evt(BLE_HCI_EVCODE_AUTH_CMP, &auth_cmp, sizeof auth_cmp);

    gap_event = ble_br_test_util_gap_event_next();
    TEST_ASSERT_FATAL(gap_event != NULL);
    TEST_ASSERT(gap_event->type == BLE_BR_GAP_EVENT_ENC_CHANGE);
    TEST_ASSERT(!gap_event->enc_change.encrypted);

    ble_br_hfp_hf_test_util_verify_connect(BLE_HS_HCI_ERR(BLE_ERR_AUTH_FAIL));
    ble_br_hfp_hf_test_util_verify_no_event();

    /*** The connection is lost as the link gets authenticated. */
    ble_br_test_util_ack_set(BLE_HCI_OCF_AUTH_REQUESTED, 0);
    rc = ble_br_hfp_hf_connect(2);
    TEST_ASSERT_FATAL(rc == 0);
    ble_hs_test_util_hci_verify_tx(BLE_HCI_OGF_LINK_CTRL,
                                   BLE_HCI_OCF_AUTH_REQUESTED, &param_len);

    ble_hs_test_util_hci_rx_disconn_complete_event(2, 0, BLE_ERR_CONN_SPVN_TMO);

    ble_br_hfp_hf_test_util_verify_connect(BLE_HS_ENOTCONN);
    ble_br_hfp_hf_test_util_verify_no_event();

    ble_br_test_util_verify_tx_none();
    ble_hs_test_util_assert_mbufs_freed(NULL);
}

/**
 * Has the audio gateway ask for an audio connection, and verifies the host
 * accepts it with the specified settings.
 */
static void
ble_br_hfp_hf_test_util_rx_audio(uint8_t link_type,
                                 const struct ble_br_sco_params *params)
{
    const struct ble_br_hfp_hf_event *event;

    ble_br_test_util_ack_set(BLE_HCI_OCF_ACCEPT_SYNCH_CONN_REQ, 0);
    ble_br_test_util_rx_conn_request(ble_br_hfp_hf_test_peer_addr, link_type);
    ble_br_test_util_verify_tx_accept_synch_conn(ble_br_hfp_hf_test_peer_addr, params);
    ble_br_hfp_hf_test_util_verify_no_event();

    ble_br_test_util_rx_synch_conn_cmp(0, BLE_BR_HFP_HF_TEST_SCO_HANDLE,
                                       ble_br_hfp_hf_test_peer_addr, link_type);

    event = ble_br_hfp_hf_test_util_event_next();
    TEST_ASSERT(event->type == BLE_BR_HFP_HF_EVENT_AUDIO_CONNECT);
    TEST_ASSERT(event->audio_connect.status == 0);
    TEST_ASSERT(event->audio_connect.sco_handle == BLE_BR_HFP_HF_TEST_SCO_HANDLE);
    if (params->voice_setting == BLE_HCI_VOICE_SETTING_PCM16_CVSD) {
        TEST_ASSERT(event->audio_connect.codec == BLE_BR_HFP_HF_CODEC_CVSD);
    } else {
        TEST_ASSERT(event->audio_connect.codec == BLE_BR_HFP_HF_CODEC_MSBC);
    }
}

/**
 * Has the audio gateway end the audio connection.
 */
static void
ble_br_hfp_hf_test_util_rx_audio_disconnect(void)
{
    const struct ble_br_hfp_hf_event *event;

    ble_hs_test_util_hci_rx_disconn_complete_event(BLE_BR_HFP_HF_TEST_SCO_HANDLE,
                                                   0, BLE_ERR_REM_USER_CONN_TERM);

    event = ble_br_hfp_hf_test_util_event_next();
    TEST_ASSERT(event->type == BLE_BR_HFP_HF_EVENT_AUDIO_DISCONNECT);
    TEST_ASSERT(event->audio_disconnect.sco_handle == BLE_BR_HFP_HF_TEST_SCO_HANDLE);
}

TEST_CASE_SELF(ble_br_hfp_hf_test_audio)
{
    /* The S4 settings of the profile. */
    static const struct ble_br_sco_params params_s4 = {
        .voice_setting = BLE_HCI_VOICE_SETTING_PCM16_CVSD,
        .max_latency = 12,
        .retrans_effort = BLE_HCI_SYNCH_RETRANS_QUALITY,
        .pkt_type = BLE_BR_HFP_HF_TEST_PKT_NO_EDR_BUT_2EV3,
    };
    static const uint8_t other_addr[BLE_DEV_ADDR_LEN] = {
        0x11, 0x12, 0x13, 0x14, 0x15, 0x16,
    };
    const struct ble_br_hfp_hf_event *event;
    uint8_t param_len;
    uint8_t *param;
    int rc;

    ble_br_hfp_hf_test_util_init(1);

    /*** No audio without a service level connection. */
    ble_br_test_util_ack_set(BLE_HCI_OCF_REJECT_SYNCH_CONN_REQ, 0);
    ble_br_test_util_rx_conn_request(ble_br_hfp_hf_test_addr, BLE_HCI_LINK_TYPE_ESCO);
    param = ble_hs_test_util_hci_verify_tx(
        BLE_HCI_OGF_LINK_CTRL, BLE_HCI_OCF_REJECT_SYNCH_CONN_REQ, &param_len);
    TEST_ASSERT(memcmp(param, ble_br_hfp_hf_test_addr, BLE_DEV_ADDR_LEN) == 0);

    rc = ble_br_hfp_hf_audio_connect(2);
    TEST_ASSERT(rc == BLE_HS_ENOTCONN);

    /*** An audio gateway with the eSCO S4 settings. */
    ble_br_hfp_hf_test_util_connect(BLE_BR_HFP_HF_TEST_AG_FEAT_S4);

    ble_br_hfp_hf_test_util_rx_audio(BLE_HCI_LINK_TYPE_ESCO,
                                     &ble_br_hfp_hf_test_params_esco);
    ble_br_hfp_hf_test_util_rx_audio_disconnect();

    /* A SCO connection. */
    ble_br_hfp_hf_test_util_rx_audio(BLE_HCI_LINK_TYPE_SCO,
                                     &ble_br_hfp_hf_test_params_sco);
    ble_br_hfp_hf_test_util_rx_audio_disconnect();

    /* Only the audio gateway gets audio. */
    ble_br_test_util_ack_set(BLE_HCI_OCF_REJECT_SYNCH_CONN_REQ, 0);
    ble_br_test_util_rx_conn_request(other_addr, BLE_HCI_LINK_TYPE_ESCO);
    param = ble_hs_test_util_hci_verify_tx(
        BLE_HCI_OGF_LINK_CTRL, BLE_HCI_OCF_REJECT_SYNCH_CONN_REQ, &param_len);
    TEST_ASSERT(memcmp(param, other_addr, BLE_DEV_ADDR_LEN) == 0);

    /*** The audio connection fails to get set up. */
    ble_br_test_util_ack_set(BLE_HCI_OCF_ACCEPT_SYNCH_CONN_REQ, 0);
    ble_br_test_util_rx_conn_request(ble_br_hfp_hf_test_addr, BLE_HCI_LINK_TYPE_ESCO);
    ble_br_test_util_verify_tx_accept_synch_conn(ble_br_hfp_hf_test_addr,
                                                 &ble_br_hfp_hf_test_params_esco);
    ble_br_test_util_rx_synch_conn_cmp(BLE_ERR_CONN_ACCEPT_TMO, 0,
                                       ble_br_hfp_hf_test_addr,
                                       BLE_HCI_LINK_TYPE_ESCO);

    event = ble_br_hfp_hf_test_util_event_next();
    TEST_ASSERT(event->type == BLE_BR_HFP_HF_EVENT_AUDIO_CONNECT);
    TEST_ASSERT(event->audio_connect.status == BLE_HS_HCI_ERR(BLE_ERR_CONN_ACCEPT_TMO));

    /*** We set the audio connection up, and end it. */
    rc = ble_br_hfp_hf_audio_connect(3);
    TEST_ASSERT(rc == BLE_HS_ENOTCONN);

    ble_br_test_util_ack_set(BLE_HCI_OCF_SETUP_SYNCH_CONN, 0);
    rc = ble_br_hfp_hf_audio_connect(2);
    TEST_ASSERT_FATAL(rc == 0);

    param = ble_hs_test_util_hci_verify_tx(
        BLE_HCI_OGF_LINK_CTRL, BLE_HCI_OCF_SETUP_SYNCH_CONN, &param_len);
    TEST_ASSERT(param_len == sizeof(struct ble_hci_lc_setup_synch_conn_cp));
    TEST_ASSERT(get_le16(param + 0) == 2);
    TEST_ASSERT(get_le16(param + 10) == params_s4.max_latency);
    TEST_ASSERT(get_le16(param + 12) == params_s4.voice_setting);
    TEST_ASSERT(param[14] == params_s4.retrans_effort);
    TEST_ASSERT(get_le16(param + 15) == params_s4.pkt_type);

    rc = ble_br_hfp_hf_audio_connect(2);
    TEST_ASSERT(rc == BLE_HS_EALREADY);

    ble_br_test_util_rx_synch_conn_cmp(0, BLE_BR_HFP_HF_TEST_SCO_HANDLE,
                                       ble_br_hfp_hf_test_addr,
                                       BLE_HCI_LINK_TYPE_ESCO);
    event = ble_br_hfp_hf_test_util_event_next();
    TEST_ASSERT(event->type == BLE_BR_HFP_HF_EVENT_AUDIO_CONNECT);
    TEST_ASSERT(event->audio_connect.status == 0);
    TEST_ASSERT(event->audio_connect.sco_handle == BLE_BR_HFP_HF_TEST_SCO_HANDLE);

    rc = ble_br_hfp_hf_audio_disconnect(3);
    TEST_ASSERT(rc == BLE_HS_ENOTCONN);

    ble_hs_test_util_hci_ack_set_disconnect(0);
    rc = ble_br_hfp_hf_audio_disconnect(2);
    TEST_ASSERT(rc == 0);
    ble_hs_test_util_hci_verify_tx_disconnect(BLE_BR_HFP_HF_TEST_SCO_HANDLE,
                                              BLE_ERR_REM_USER_CONN_TERM);

    ble_br_hfp_hf_test_util_rx_audio_disconnect();

    rc = ble_br_hfp_hf_audio_disconnect(2);
    TEST_ASSERT(rc == BLE_HS_ENOTCONN);

    /*** An audio gateway without the eSCO S4 settings. */
    ble_hs_test_util_hci_rx_disconn_complete_event(2, 0, BLE_ERR_CONN_SPVN_TMO);
    ble_br_hfp_hf_test_util_verify_event(BLE_BR_HFP_HF_EVENT_DISCONNECT);
    ble_br_hfp_hf_test_util_verify_no_event();

    ble_br_test_util_tx_queue_clear();
    ble_br_test_util_gap_event_next();
    ble_br_test_util_create_conn(2, ble_br_hfp_hf_test_addr, 1);
    ble_br_hfp_hf_test_util_connect(BLE_BR_HFP_HF_TEST_AG_FEAT_NO_S4);

    ble_br_hfp_hf_test_util_rx_audio(BLE_HCI_LINK_TYPE_ESCO,
                                     &ble_br_hfp_hf_test_params_esco);
    ble_br_hfp_hf_test_util_rx_audio_disconnect();

    ble_br_hfp_hf_test_util_verify_no_event();
    ble_br_test_util_verify_tx_none();
    ble_hs_test_util_assert_mbufs_freed(NULL);
}

TEST_CASE_SELF(ble_br_hfp_hf_test_audio_close)
{
    const struct ble_br_sco_params *params = &ble_br_hfp_hf_test_params_esco;
    const struct ble_br_hfp_hf_event *event;
    int rc;

    ble_br_hfp_hf_test_util_init(1);

    /*** We disconnect while audio is up: the audio ends first. */
    ble_br_hfp_hf_test_util_connect(BLE_BR_HFP_HF_TEST_AG_FEAT_S4);
    ble_br_hfp_hf_test_util_rx_audio(BLE_HCI_LINK_TYPE_ESCO, params);

    ble_hs_test_util_hci_ack_set_disconnect(0);
    rc = ble_br_hfp_hf_disconnect(2);
    TEST_ASSERT(rc == 0);

    ble_hs_test_util_hci_verify_tx_disconnect(BLE_BR_HFP_HF_TEST_SCO_HANDLE,
                                              BLE_ERR_REM_USER_CONN_TERM);
    TEST_ASSERT(ble_hs_test_util_hci_out_first() == NULL);

    event = ble_br_hfp_hf_test_util_event_next();
    TEST_ASSERT(event->type == BLE_BR_HFP_HF_EVENT_AUDIO_DISCONNECT);
    TEST_ASSERT(event->audio_disconnect.sco_handle == BLE_BR_HFP_HF_TEST_SCO_HANDLE);
    ble_br_hfp_hf_test_util_verify_event(BLE_BR_HFP_HF_EVENT_DISCONNECT);
    ble_br_hfp_hf_test_util_verify_no_event();
    ble_br_hfp_hf_test_util_verify_tx_close();

    /* The application was told already as the controller confirms. */
    ble_hs_test_util_hci_rx_disconn_complete_event(BLE_BR_HFP_HF_TEST_SCO_HANDLE,
                                                   0, BLE_ERR_CONN_TERM_LOCAL);
    ble_br_hfp_hf_test_util_verify_no_event();

    rc = ble_br_hfp_hf_audio_disconnect(2);
    TEST_ASSERT(rc == BLE_HS_ENOTCONN);

    /*** The audio gateway closes the link while audio is up. */
    ble_br_hfp_hf_test_util_connect(BLE_BR_HFP_HF_TEST_AG_FEAT_S4);
    ble_br_hfp_hf_test_util_rx_audio(BLE_HCI_LINK_TYPE_ESCO, params);

    ble_hs_test_util_hci_ack_set_disconnect(0);
    ble_br_test_util_rfcomm_rx(
        &ble_br_hfp_hf_test_chan,
        BLE_BR_TEST_UTIL_RFCOMM_ADDR(ble_br_hfp_hf_test_dlci, 1),
        BLE_BR_TEST_UTIL_RFCOMM_DISC | BLE_BR_TEST_UTIL_RFCOMM_PF, -1, NULL, 0);
    ble_br_test_util_tx_queue_clear();

    ble_hs_test_util_hci_verify_tx_disconnect(BLE_BR_HFP_HF_TEST_SCO_HANDLE,
                                              BLE_ERR_REM_USER_CONN_TERM);

    event = ble_br_hfp_hf_test_util_event_next();
    TEST_ASSERT(event->type == BLE_BR_HFP_HF_EVENT_AUDIO_DISCONNECT);
    TEST_ASSERT(event->audio_disconnect.sco_handle == BLE_BR_HFP_HF_TEST_SCO_HANDLE);
    ble_br_hfp_hf_test_util_verify_event(BLE_BR_HFP_HF_EVENT_DISCONNECT);
    ble_br_hfp_hf_test_util_verify_no_event();

    ble_hs_test_util_hci_rx_disconn_complete_event(BLE_BR_HFP_HF_TEST_SCO_HANDLE,
                                                   0, BLE_ERR_CONN_TERM_LOCAL);
    ble_br_hfp_hf_test_util_verify_no_event();

    /*** The connection is lost while audio is up. */
    ble_hs_test_util_hci_rx_disconn_complete_event(2, 0, BLE_ERR_CONN_SPVN_TMO);
    ble_br_test_util_tx_queue_clear();
    ble_br_test_util_gap_event_next();
    ble_br_test_util_create_conn(2, ble_br_hfp_hf_test_addr, 1);

    ble_br_hfp_hf_test_util_connect(BLE_BR_HFP_HF_TEST_AG_FEAT_S4);
    ble_br_hfp_hf_test_util_rx_audio(BLE_HCI_LINK_TYPE_ESCO, params);

    ble_hs_test_util_hci_rx_disconn_complete_event(2, 0, BLE_ERR_CONN_SPVN_TMO);

    /* Nothing is asked of the controller: the links are gone. */
    TEST_ASSERT(ble_hs_test_util_hci_out_first() == NULL);

    event = ble_br_hfp_hf_test_util_event_next();
    TEST_ASSERT(event->type == BLE_BR_HFP_HF_EVENT_AUDIO_DISCONNECT);
    TEST_ASSERT(event->audio_disconnect.sco_handle == BLE_BR_HFP_HF_TEST_SCO_HANDLE);
    ble_br_hfp_hf_test_util_verify_event(BLE_BR_HFP_HF_EVENT_DISCONNECT);
    ble_br_hfp_hf_test_util_verify_no_event();

    ble_br_test_util_verify_tx_none();
    ble_hs_test_util_assert_mbufs_freed(NULL);
}

TEST_CASE_SELF(ble_br_hfp_hf_test_audio_no_edr)
{
    /* A controller without the EDR eSCO 2 Mbps mode. */
    ble_br_hfp_hf_test_util_init_features(1, ble_br_hfp_hf_test_features_no_edr);
    ble_br_hfp_hf_test_util_connect(BLE_BR_HFP_HF_TEST_AG_FEAT_CODEC);

    /*** CVSD: no 2-EV3 packets. */
    ble_br_hfp_hf_test_util_rx_audio(BLE_HCI_LINK_TYPE_ESCO,
                                     &ble_br_hfp_hf_test_params_esco_no_edr);
    ble_br_hfp_hf_test_util_rx_audio_disconnect();

    ble_br_hfp_hf_test_util_rx_audio(BLE_HCI_LINK_TYPE_SCO,
                                     &ble_br_hfp_hf_test_params_sco);
    ble_br_hfp_hf_test_util_rx_audio_disconnect();

#if MYNEWT_VAL(BLE_BREDR_HFP_HF_WBS)
    /*** mSBC: the same, with transparent data. */
    ble_br_hfp_hf_test_util_rx("\r\n+BCS: 2\r\n");
    ble_br_hfp_hf_test_util_verify_tx("AT+BCS=2\r");
    ble_br_hfp_hf_test_util_rx("\r\nOK\r\n");

    ble_br_hfp_hf_test_util_rx_audio(BLE_HCI_LINK_TYPE_ESCO,
                                     &ble_br_hfp_hf_test_params_msbc_no_edr);
    ble_br_hfp_hf_test_util_rx_audio_disconnect();
#endif

    ble_br_hfp_hf_test_util_verify_no_event();
    ble_br_test_util_verify_tx_none();
    ble_hs_test_util_assert_mbufs_freed(NULL);
}

/* The settings of the profile for an audio connection with CVSD the host
 * sets up, from the one it prefers down.
 */
#define BLE_BR_HFP_HF_TEST_S4 0
#define BLE_BR_HFP_HF_TEST_S3 1
#define BLE_BR_HFP_HF_TEST_S2 2
#define BLE_BR_HFP_HF_TEST_S1 3
#define BLE_BR_HFP_HF_TEST_D1 4
#define BLE_BR_HFP_HF_TEST_D0 5

static const struct ble_br_sco_params ble_br_hfp_hf_test_settings[] = {
    [BLE_BR_HFP_HF_TEST_S4] = {
        .voice_setting = BLE_HCI_VOICE_SETTING_PCM16_CVSD,
        .max_latency = 12,
        .retrans_effort = BLE_HCI_SYNCH_RETRANS_QUALITY,
        .pkt_type = BLE_BR_HFP_HF_TEST_PKT_NO_EDR_BUT_2EV3,
    },
    [BLE_BR_HFP_HF_TEST_S3] = {
        .voice_setting = BLE_HCI_VOICE_SETTING_PCM16_CVSD,
        .max_latency = 10,
        .retrans_effort = BLE_HCI_SYNCH_RETRANS_POWER,
        .pkt_type = BLE_BR_HFP_HF_TEST_PKT_NO_EDR_BUT_2EV3,
    },
    [BLE_BR_HFP_HF_TEST_S2] = {
        .voice_setting = BLE_HCI_VOICE_SETTING_PCM16_CVSD,
        .max_latency = 7,
        .retrans_effort = BLE_HCI_SYNCH_RETRANS_POWER,
        .pkt_type = BLE_BR_HFP_HF_TEST_PKT_NO_EDR_BUT_2EV3,
    },
    [BLE_BR_HFP_HF_TEST_S1] = {
        .voice_setting = BLE_HCI_VOICE_SETTING_PCM16_CVSD,
        .max_latency = 7,
        .retrans_effort = BLE_HCI_SYNCH_RETRANS_POWER,
        .pkt_type = BLE_HCI_SYNCH_PKT_EV3 | BLE_BR_HFP_HF_TEST_PKT_NO_EDR,
    },
    [BLE_BR_HFP_HF_TEST_D1] = {
        .voice_setting = BLE_HCI_VOICE_SETTING_PCM16_CVSD,
        .max_latency = BLE_HCI_SYNCH_LATENCY_DONT_CARE,
        .retrans_effort = BLE_HCI_SYNCH_RETRANS_DONT_CARE,
        .pkt_type = BLE_HCI_SYNCH_PKT_HV3 | BLE_BR_HFP_HF_TEST_PKT_NO_EDR,
    },
    [BLE_BR_HFP_HF_TEST_D0] = {
        .voice_setting = BLE_HCI_VOICE_SETTING_PCM16_CVSD,
        .max_latency = BLE_HCI_SYNCH_LATENCY_DONT_CARE,
        .retrans_effort = BLE_HCI_SYNCH_RETRANS_DONT_CARE,
        .pkt_type = BLE_HCI_SYNCH_PKT_HV1 | BLE_BR_HFP_HF_TEST_PKT_NO_EDR,
    },
};

/**
 * Verifies the host asked the controller for an audio connection with one
 * of the settings of the profile.
 */
static void
ble_br_hfp_hf_test_util_verify_tx_setup(int setting)
{
    const struct ble_br_sco_params *params;
    uint8_t param_len;
    uint8_t *param;

    params = &ble_br_hfp_hf_test_settings[setting];

    param = ble_hs_test_util_hci_verify_tx(
        BLE_HCI_OGF_LINK_CTRL, BLE_HCI_OCF_SETUP_SYNCH_CONN, &param_len);
    TEST_ASSERT(param_len == sizeof(struct ble_hci_lc_setup_synch_conn_cp));
    TEST_ASSERT(get_le16(param + 0) == 2);
    TEST_ASSERT(get_le32(param + 2) == 8000);
    TEST_ASSERT(get_le32(param + 6) == 8000);
    TEST_ASSERT(get_le16(param + 10) == params->max_latency);
    TEST_ASSERT(get_le16(param + 12) == params->voice_setting);
    TEST_ASSERT(param[14] == params->retrans_effort);
    TEST_ASSERT(get_le16(param + 15) == params->pkt_type);
}

/**
 * Has the application take the audio, which the host asks the controller
 * for with the specified setting.
 */
static void
ble_br_hfp_hf_test_util_audio_setup(int setting)
{
    int rc;

    ble_br_test_util_ack_set(BLE_HCI_OCF_SETUP_SYNCH_CONN, 0);
    rc = ble_br_hfp_hf_audio_connect(2);
    TEST_ASSERT_FATAL(rc == 0);
    ble_br_hfp_hf_test_util_verify_tx_setup(setting);
    TEST_ASSERT(ble_hs_test_util_hci_out_first() == NULL);
    ble_br_hfp_hf_test_util_verify_no_event();
}

/**
 * Has the audio connection the host set up fail.
 */
static void
ble_br_hfp_hf_test_util_rx_setup_fail(uint8_t status)
{
    ble_br_test_util_rx_synch_conn_cmp(status, 0, ble_br_hfp_hf_test_addr,
                                       BLE_HCI_LINK_TYPE_ESCO);
}

/**
 * Has the audio connection the host set up fail, and verifies the host asks
 * for it again with the specified setting.
 */
static void
ble_br_hfp_hf_test_util_rx_setup_retry(uint8_t status, int setting)
{
    ble_br_test_util_ack_set(BLE_HCI_OCF_SETUP_SYNCH_CONN, 0);
    ble_br_hfp_hf_test_util_rx_setup_fail(status);
    ble_br_hfp_hf_test_util_verify_tx_setup(setting);
    TEST_ASSERT(ble_hs_test_util_hci_out_first() == NULL);
    ble_br_hfp_hf_test_util_verify_no_event();
}

/**
 * Has the audio connection the host set up or accepted come up.
 */
static void
ble_br_hfp_hf_test_util_rx_audio_up(uint8_t link_type)
{
    const struct ble_br_hfp_hf_event *event;

    ble_br_test_util_rx_synch_conn_cmp(0, BLE_BR_HFP_HF_TEST_SCO_HANDLE,
                                       ble_br_hfp_hf_test_addr, link_type);

    event = ble_br_hfp_hf_test_util_event_next();
    TEST_ASSERT(event->type == BLE_BR_HFP_HF_EVENT_AUDIO_CONNECT);
    TEST_ASSERT(event->audio_connect.status == 0);
    TEST_ASSERT(event->audio_connect.sco_handle == BLE_BR_HFP_HF_TEST_SCO_HANDLE);
    TEST_ASSERT(event->audio_connect.codec == BLE_BR_HFP_HF_CODEC_CVSD);
}

/**
 * Has the application end the service level connection.
 */
static void
ble_br_hfp_hf_test_util_disconnect(void)
{
    int rc;

    rc = ble_br_hfp_hf_disconnect(ble_br_hfp_hf_test_conn_handle);
    TEST_ASSERT(rc == 0);
    ble_br_hfp_hf_test_util_verify_event(BLE_BR_HFP_HF_EVENT_DISCONNECT);
    ble_br_hfp_hf_test_util_verify_no_event();
    ble_br_hfp_hf_test_util_verify_tx_close();
}

/**
 * Has the application end the service level connection as it waits for the
 * audio it asked for: it is told the audio does not come first.
 */
static void
ble_br_hfp_hf_test_util_disconnect_audio_pending(void)
{
    int rc;

    rc = ble_br_hfp_hf_disconnect(ble_br_hfp_hf_test_conn_handle);
    TEST_ASSERT(rc == 0);
    ble_br_hfp_hf_test_util_verify_audio_fail(BLE_HS_EDONE);
    ble_br_hfp_hf_test_util_verify_event(BLE_BR_HFP_HF_EVENT_DISCONNECT);
    ble_br_hfp_hf_test_util_verify_no_event();
    ble_br_hfp_hf_test_util_verify_tx_close();
}

/**
 * Has an audio connection nobody owns anymore come up, and verifies the
 * host ends it without telling the application.
 */
static void
ble_br_hfp_hf_test_util_rx_audio_orphan(void)
{
    ble_hs_test_util_hci_ack_set_disconnect(0);
    ble_br_test_util_rx_synch_conn_cmp(0, BLE_BR_HFP_HF_TEST_SCO_HANDLE,
                                       ble_br_hfp_hf_test_addr,
                                       BLE_HCI_LINK_TYPE_ESCO);
    ble_hs_test_util_hci_verify_tx_disconnect(BLE_BR_HFP_HF_TEST_SCO_HANDLE,
                                              BLE_ERR_REM_USER_CONN_TERM);
    TEST_ASSERT(ble_hs_test_util_hci_out_first() == NULL);
    ble_br_hfp_hf_test_util_verify_no_event();

    ble_hs_test_util_hci_rx_disconn_complete_event(BLE_BR_HFP_HF_TEST_SCO_HANDLE,
                                                   0, BLE_ERR_CONN_TERM_LOCAL);
    ble_br_hfp_hf_test_util_verify_no_event();
}

/**
 * Has the other audio gateway be the peer from now on.
 */
static void
ble_br_hfp_hf_test_util_select(uint16_t conn_handle)
{
    struct ble_br_test_util_chan chan = ble_br_hfp_hf_test_chan;
    uint8_t dlci = ble_br_hfp_hf_test_dlci;
    uint8_t cr = ble_br_hfp_hf_test_cr;
    int rx_cnt = ble_br_hfp_hf_test_rx_cnt;

    TEST_ASSERT_FATAL(conn_handle != ble_br_hfp_hf_test_conn_handle);

    ble_br_hfp_hf_test_chan = ble_br_hfp_hf_test_other_chan;
    ble_br_hfp_hf_test_dlci = ble_br_hfp_hf_test_other_dlci;
    ble_br_hfp_hf_test_cr = ble_br_hfp_hf_test_other_cr;
    ble_br_hfp_hf_test_rx_cnt = ble_br_hfp_hf_test_other_rx_cnt;

    ble_br_hfp_hf_test_other_chan = chan;
    ble_br_hfp_hf_test_other_dlci = dlci;
    ble_br_hfp_hf_test_other_cr = cr;
    ble_br_hfp_hf_test_other_rx_cnt = rx_cnt;

    ble_br_hfp_hf_test_conn_handle = conn_handle;
    ble_br_hfp_hf_test_peer_addr =
        conn_handle == 2 ? ble_br_hfp_hf_test_addr : ble_br_hfp_hf_test_addr2;
}

TEST_CASE_SELF(ble_br_hfp_hf_test_two_ags)
{
    uint8_t param_len;
    uint8_t *param;
    int rc;

    ble_br_hfp_hf_test_util_init(1);
    ble_br_test_util_create_conn(3, ble_br_hfp_hf_test_addr2, 1);

    /*** Each audio gateway gets a connection of its own. */
    ble_br_hfp_hf_test_util_connect(BLE_BR_HFP_HF_TEST_AG_FEAT_S4);

    rc = ble_br_hfp_hf_answer(3);
    TEST_ASSERT(rc == BLE_HS_ENOTCONN);

    ble_br_hfp_hf_test_util_select(3);
    ble_br_hfp_hf_test_util_connect(BLE_BR_HFP_HF_TEST_AG_FEAT_NO_S4);

    rc = ble_br_hfp_hf_connect(3);
    TEST_ASSERT(rc == BLE_HS_EALREADY);
    rc = ble_br_hfp_hf_connect(2);
    TEST_ASSERT(rc == BLE_HS_EALREADY);

    /*** A command goes to the audio gateway it is for, and so does its
     * result.
     */
    rc = ble_br_hfp_hf_answer(3);
    TEST_ASSERT(rc == 0);
    ble_br_hfp_hf_test_util_verify_tx("ATA\r");
    ble_br_test_util_verify_tx_none();

    ble_br_hfp_hf_test_util_select(2);
    rc = ble_br_hfp_hf_hangup(2);
    TEST_ASSERT(rc == 0);
    ble_br_hfp_hf_test_util_verify_tx("AT+CHUP\r");
    ble_br_hfp_hf_test_util_rx("\r\nERROR\r\n");
    ble_br_hfp_hf_test_util_verify_cmd_complete(BLE_HS_EREJECT);
    ble_br_hfp_hf_test_util_verify_no_event();

    ble_br_hfp_hf_test_util_select(3);
    ble_br_hfp_hf_test_util_rx("\r\nOK\r\n");
    ble_br_hfp_hf_test_util_verify_cmd_complete(0);

    /*** What an audio gateway tells is told with its connection. */
    ble_br_hfp_hf_test_util_select(2);
    ble_br_hfp_hf_test_util_rx("\r\n+CIEV: 2,1\r\n");
    ble_br_hfp_hf_test_util_verify_indicator(BLE_BR_HFP_HF_IND_CALL, 1);

    ble_br_hfp_hf_test_util_select(3);
    ble_br_hfp_hf_test_util_rx("\r\nRING\r\n");
    ble_br_hfp_hf_test_util_verify_event(BLE_BR_HFP_HF_EVENT_RING);
    ble_br_hfp_hf_test_util_verify_no_event();

    /*** The gain is told to the audio gateway asked for. */
    rc = ble_br_hfp_hf_set_volume(3, 7);
    TEST_ASSERT(rc == 0);
    ble_br_hfp_hf_test_util_verify_tx("AT+VGS=7\r");
    ble_br_test_util_verify_tx_none();
    ble_br_hfp_hf_test_util_rx("\r\nOK\r\n");
    ble_br_hfp_hf_test_util_verify_cmd_complete(0);

    /*** One audio gateway has the audio at a time. */
    ble_br_hfp_hf_test_util_rx_audio(BLE_HCI_LINK_TYPE_ESCO,
                                     &ble_br_hfp_hf_test_params_esco);

    ble_br_test_util_ack_set(BLE_HCI_OCF_REJECT_SYNCH_CONN_REQ, 0);
    ble_br_test_util_rx_conn_request(ble_br_hfp_hf_test_addr, BLE_HCI_LINK_TYPE_ESCO);
    param = ble_hs_test_util_hci_verify_tx(
        BLE_HCI_OGF_LINK_CTRL, BLE_HCI_OCF_REJECT_SYNCH_CONN_REQ, &param_len);
    TEST_ASSERT(memcmp(param, ble_br_hfp_hf_test_addr, BLE_DEV_ADDR_LEN) == 0);

    rc = ble_br_hfp_hf_audio_connect(2);
    TEST_ASSERT(rc == BLE_HS_EALREADY);
    TEST_ASSERT(ble_hs_test_util_hci_out_first() == NULL);
    ble_br_hfp_hf_test_util_verify_no_event();

    /* The audio of an audio gateway is not the other one's to give back. */
    rc = ble_br_hfp_hf_audio_disconnect(2);
    TEST_ASSERT(rc != 0);
    TEST_ASSERT(ble_hs_test_util_hci_out_first() == NULL);

    ble_br_hfp_hf_test_util_rx_audio_disconnect();

    ble_br_hfp_hf_test_util_select(2);
    ble_br_hfp_hf_test_util_rx_audio(BLE_HCI_LINK_TYPE_ESCO,
                                     &ble_br_hfp_hf_test_params_esco);

    /*** An audio gateway that goes leaves the other one as it is. */
    ble_hs_test_util_hci_rx_disconn_complete_event(3, 0, BLE_ERR_CONN_SPVN_TMO);
    ble_br_test_util_gap_event_next();
    ble_br_test_util_tx_queue_clear();

    ble_br_hfp_hf_test_util_select(3);
    ble_br_hfp_hf_test_util_verify_event(BLE_BR_HFP_HF_EVENT_DISCONNECT);
    ble_br_hfp_hf_test_util_verify_no_event();

    rc = ble_br_hfp_hf_answer(3);
    TEST_ASSERT(rc == BLE_HS_ENOTCONN);

    ble_br_hfp_hf_test_util_select(2);
    ble_br_hfp_hf_test_util_rx("\r\n+CIEV: 2,0\r\n");
    ble_br_hfp_hf_test_util_verify_indicator(BLE_BR_HFP_HF_IND_CALL, 0);
    ble_br_hfp_hf_test_util_rx_audio_disconnect();

    /*** The audio gateway that is back takes the connection that is free,
     * and is told the gain of the device.
     */
    ble_br_test_util_create_conn(3, ble_br_hfp_hf_test_addr2, 1);
    ble_br_hfp_hf_test_util_select(3);
    ble_br_hfp_hf_test_spk_gain = 7;
    ble_br_hfp_hf_test_util_connect(BLE_BR_HFP_HF_TEST_AG_FEAT_S4);

    ble_br_hfp_hf_test_util_disconnect();

    ble_br_hfp_hf_test_util_select(2);
    ble_br_hfp_hf_test_util_disconnect();

    ble_br_test_util_verify_tx_none();
    ble_hs_test_util_assert_mbufs_freed(NULL);
}

TEST_CASE_SELF(ble_br_hfp_hf_test_slc_tolerant)
{
    int rc;

    ble_br_hfp_hf_test_util_init(1);

    /*** The audio gateway refuses to give the values of its indicators:
     * their changes are still told.
     */
    ble_br_hfp_hf_test_util_rx_open();
    ble_br_hfp_hf_test_util_verify_tx_brsf();
    ble_br_hfp_hf_test_util_rx("\r\n+BRSF: 2049\r\n\r\nOK\r\n");

    ble_br_hfp_hf_test_util_verify_tx("AT+CIND=?\r");
    ble_br_hfp_hf_test_util_rx(ble_br_hfp_hf_test_cind1);
    ble_br_hfp_hf_test_util_rx(ble_br_hfp_hf_test_cind2);
    ble_br_hfp_hf_test_util_rx("\r\nOK\r\n");

    ble_br_hfp_hf_test_util_verify_tx("AT+CIND?\r");
    ble_br_hfp_hf_test_util_rx("\r\nERROR\r\n");
    ble_br_hfp_hf_test_util_verify_no_event();

    ble_br_hfp_hf_test_util_verify_tx("AT+CMER=3,0,0,1\r");
    ble_br_hfp_hf_test_util_rx("\r\nOK\r\n");
    ble_br_hfp_hf_test_util_slc_done(2049);

    ble_br_hfp_hf_test_util_rx("\r\n+CIEV: 2,1\r\n");
    ble_br_hfp_hf_test_util_verify_indicator(BLE_BR_HFP_HF_IND_CALL, 1);

    ble_br_hfp_hf_test_util_disconnect();

    /*** The audio gateway refuses to list its indicators: the ones of the
     * audio gateway before it are not taken for its, and none is told.
     */
    ble_br_hfp_hf_test_util_rx_open();
    ble_br_hfp_hf_test_util_verify_tx_brsf();
    ble_br_hfp_hf_test_util_rx("\r\n+BRSF: 2049\r\n\r\nOK\r\n");

    ble_br_hfp_hf_test_util_verify_tx("AT+CIND=?\r");
    ble_br_hfp_hf_test_util_rx("\r\nERROR\r\n");

    ble_br_hfp_hf_test_util_verify_tx("AT+CIND?\r");
    ble_br_hfp_hf_test_util_rx("\r\n+CIND: 1,0,0,0,4,0,5\r\n\r\nOK\r\n");
    ble_br_hfp_hf_test_util_verify_no_event();

    ble_br_hfp_hf_test_util_verify_tx("AT+CMER=3,0,0,1\r");
    ble_br_hfp_hf_test_util_rx("\r\nOK\r\n");
    ble_br_hfp_hf_test_util_slc_done(2049);

    ble_br_hfp_hf_test_util_rx("\r\n+CIEV: 2,1\r\n");
    ble_br_hfp_hf_test_util_rx("\r\n+CIEV: 1,0\r\n");
    ble_br_hfp_hf_test_util_verify_no_event();

    ble_br_hfp_hf_test_util_disconnect();

    /*** The audio gateway refuses to report the changes of its indicators,
     * and then to send the number of the caller.
     */
    ble_br_hfp_hf_test_util_rx_open();
    ble_br_hfp_hf_test_util_verify_tx_brsf();
    ble_br_hfp_hf_test_util_rx("\r\n+BRSF: 2049\r\n\r\nOK\r\n");

    ble_br_hfp_hf_test_util_verify_tx("AT+CIND=?\r");
    ble_br_hfp_hf_test_util_rx("\r\n+CIND: (\"call\",(0,1))\r\n\r\nOK\r\n");

    ble_br_hfp_hf_test_util_verify_tx("AT+CIND?\r");
    ble_br_hfp_hf_test_util_rx("\r\n+CIND: 1\r\n\r\nOK\r\n");
    ble_br_hfp_hf_test_util_verify_no_event();

    ble_br_hfp_hf_test_util_verify_tx("AT+CMER=3,0,0,1\r");
    ble_br_hfp_hf_test_util_rx("\r\n+CME ERROR: 4\r\n");

    ble_br_hfp_hf_test_util_verify_connect(0);
    ble_br_hfp_hf_test_util_verify_indicator(BLE_BR_HFP_HF_IND_CALL, 1);
    ble_br_hfp_hf_test_util_verify_tx("AT+CLIP=1\r");
    ble_br_hfp_hf_test_util_rx("\r\nERROR\r\n");
    ble_br_hfp_hf_test_util_verify_no_event();
    ble_br_test_util_verify_tx_none();

    /* The connection is of use all the same. */
    rc = ble_br_hfp_hf_answer(2);
    TEST_ASSERT(rc == 0);
    ble_br_hfp_hf_test_util_verify_tx("ATA\r");
    ble_br_hfp_hf_test_util_rx("\r\nOK\r\n");
    ble_br_hfp_hf_test_util_verify_cmd_complete(0);

    ble_br_hfp_hf_test_util_verify_no_event();
    ble_br_test_util_verify_tx_none();
    ble_hs_test_util_assert_mbufs_freed(NULL);
}

TEST_CASE_SELF(ble_br_hfp_hf_test_clip)
{
    const struct ble_br_hfp_hf_event *event;

    ble_br_hfp_hf_test_util_init(1);
    ble_br_hfp_hf_test_util_connect(BLE_BR_HFP_HF_TEST_AG_FEAT_S4);

    /*** A number without quotes. */
    ble_br_hfp_hf_test_util_rx("\r\n+CLIP: 5551234,129\r\n");
    ble_br_hfp_hf_test_util_verify_clip("5551234", BLE_BR_HFP_HF_NUMBER_TYPE_UNKNOWN);

    ble_br_hfp_hf_test_util_rx("\r\n+CLIP:+15551234567,145\r\n");
    ble_br_hfp_hf_test_util_verify_clip("+15551234567",
                                        BLE_BR_HFP_HF_NUMBER_TYPE_INTERNATIONAL);

    /*** Spaces around the fields. */
    ble_br_hfp_hf_test_util_rx("\r\n+CLIP:   \"5551234\" , 129\r\n");
    ble_br_hfp_hf_test_util_verify_clip("5551234", BLE_BR_HFP_HF_NUMBER_TYPE_UNKNOWN);

    ble_br_hfp_hf_test_util_rx("\r\n+CLIP:  5551234  ,  145  \r\n");
    ble_br_hfp_hf_test_util_verify_clip("5551234",
                                        BLE_BR_HFP_HF_NUMBER_TYPE_INTERNATIONAL);

    /*** Fields after the type. */
    ble_br_hfp_hf_test_util_rx("\r\n+CLIP: \"5551234\",129,,,\"Someone\",0\r\n");
    ble_br_hfp_hf_test_util_verify_clip("5551234", BLE_BR_HFP_HF_NUMBER_TYPE_UNKNOWN);

    ble_br_hfp_hf_test_util_rx("\r\n+CLIP: 5551234,161,\"12\",128\r\n");
    ble_br_hfp_hf_test_util_verify_clip("5551234", 161);

    /*** No type, or one that is not a number or does not fit. */
    ble_br_hfp_hf_test_util_rx("\r\n+CLIP: \"5551234\"\r\n");
    ble_br_hfp_hf_test_util_verify_clip("5551234", BLE_BR_HFP_HF_NUMBER_TYPE_NONE);

    ble_br_hfp_hf_test_util_rx("\r\n+CLIP: 5551234\r\n");
    ble_br_hfp_hf_test_util_verify_clip("5551234", BLE_BR_HFP_HF_NUMBER_TYPE_NONE);

    ble_br_hfp_hf_test_util_rx("\r\n+CLIP: \"5551234\",x\r\n");
    ble_br_hfp_hf_test_util_verify_clip("5551234", BLE_BR_HFP_HF_NUMBER_TYPE_NONE);

    ble_br_hfp_hf_test_util_rx("\r\n+CLIP: 5551234,1000\r\n");
    ble_br_hfp_hf_test_util_verify_clip("5551234", BLE_BR_HFP_HF_NUMBER_TYPE_NONE);

    /*** No number. */
    ble_br_hfp_hf_test_util_rx("\r\n+CLIP: ,128\r\n");
    ble_br_hfp_hf_test_util_verify_clip("", 128);

    ble_br_hfp_hf_test_util_rx("\r\n+CLIP:\r\n");
    ble_br_hfp_hf_test_util_verify_clip("", BLE_BR_HFP_HF_NUMBER_TYPE_NONE);

    /*** A number without quotes that is longer than the host keeps. */
    ble_br_hfp_hf_test_util_rx(
        "\r\n+CLIP: 0123456789012345678901234567890123456789,129\r\n");
    event = ble_br_hfp_hf_test_util_event_next();
    TEST_ASSERT(event->type == BLE_BR_HFP_HF_EVENT_CLIP);
    TEST_ASSERT(strlen(event->clip.number) == BLE_BR_HFP_HF_NUMBER_MAX_LEN);
    TEST_ASSERT(strcmp(event->clip.number, "01234567890123456789012345678901") == 0);
    TEST_ASSERT(event->clip.type == BLE_BR_HFP_HF_NUMBER_TYPE_UNKNOWN);

    ble_br_hfp_hf_test_util_verify_no_event();
    ble_br_test_util_verify_tx_none();
    ble_hs_test_util_assert_mbufs_freed(NULL);
}

TEST_CASE_SELF(ble_br_hfp_hf_test_gains)
{
    const struct ble_br_hfp_hf_event *event;
    int rc;

    ble_br_hfp_hf_test_util_init(1);

    /*** No connection: the gain is kept. */
    rc = ble_br_hfp_hf_set_mic_gain(2, BLE_BR_HFP_HF_VOLUME_MAX + 1);
    TEST_ASSERT(rc == BLE_HS_EINVAL);
    rc = ble_br_hfp_hf_set_mic_gain(2, 3);
    TEST_ASSERT(rc == 0);
    rc = ble_br_hfp_hf_set_mic_gain(2, 4);
    TEST_ASSERT(rc == 0);
    ble_br_test_util_verify_tx_none();

    /* The audio gateway is told the gain that was set, and no other. */
    ble_br_hfp_hf_test_mic_gain = 4;
    ble_br_hfp_hf_test_util_connect(BLE_BR_HFP_HF_TEST_AG_FEAT_S4);

    /*** The application sets the gains. */
    /* No such connection: the gain is not kept. */
    rc = ble_br_hfp_hf_set_mic_gain(3, 6);
    TEST_ASSERT(rc == BLE_HS_ENOTCONN);
    rc = ble_br_hfp_hf_set_volume(3, 6);
    TEST_ASSERT(rc == BLE_HS_ENOTCONN);
    ble_br_test_util_verify_tx_none();

    rc = ble_br_hfp_hf_set_mic_gain(2, 5);
    TEST_ASSERT(rc == 0);
    ble_br_hfp_hf_test_util_verify_tx("AT+VGM=5\r");
    ble_br_hfp_hf_test_util_verify_no_event();
    ble_br_hfp_hf_test_util_rx("\r\nOK\r\n");
    ble_br_hfp_hf_test_util_verify_cmd_complete(0);

    rc = ble_br_hfp_hf_set_volume(2, 9);
    TEST_ASSERT(rc == 0);
    ble_br_hfp_hf_test_util_verify_tx("AT+VGS=9\r");
    ble_br_hfp_hf_test_util_rx("\r\nERROR\r\n");
    ble_br_hfp_hf_test_util_verify_cmd_complete(BLE_HS_EREJECT);

    /*** The audio gateway sets the gain of the microphone. */
    ble_br_hfp_hf_test_util_rx("\r\n+VGM: 7\r\n");
    event = ble_br_hfp_hf_test_util_event_next();
    TEST_ASSERT(event->type == BLE_BR_HFP_HF_EVENT_MIC_GAIN);
    TEST_ASSERT(event->mic_gain.gain == 7);

    ble_br_hfp_hf_test_util_rx("\r\n+VGM=15\r\n");
    event = ble_br_hfp_hf_test_util_event_next();
    TEST_ASSERT(event->type == BLE_BR_HFP_HF_EVENT_MIC_GAIN);
    TEST_ASSERT(event->mic_gain.gain == 15);

    /* A gain out of range, and none. */
    ble_br_hfp_hf_test_util_rx("\r\n+VGM: 16\r\n");
    ble_br_hfp_hf_test_util_rx("\r\n+VGM: -1\r\n");
    ble_br_hfp_hf_test_util_rx("\r\n+VGM:\r\n");
    ble_br_hfp_hf_test_util_rx("\r\n+VGM\r\n");
    ble_br_hfp_hf_test_util_rx("\r\n+VGS: x\r\n");
    ble_br_hfp_hf_test_util_verify_no_event();

    /*** The next audio gateway is told the gains in use: the ones the
     * application and the audio gateway set last.
     */
    ble_br_hfp_hf_test_util_disconnect();

    /* No connection given: the gain is kept. */
    rc = ble_br_hfp_hf_set_volume(BLE_HS_CONN_HANDLE_NONE, 8);
    TEST_ASSERT(rc == 0);
    ble_br_test_util_verify_tx_none();

    ble_br_hfp_hf_test_spk_gain = 8;
    ble_br_hfp_hf_test_mic_gain = 15;
    ble_br_hfp_hf_test_util_connect(BLE_BR_HFP_HF_TEST_AG_FEAT_S4);

    ble_br_hfp_hf_test_util_rx("\r\n+VGS: 2\r\n");
    event = ble_br_hfp_hf_test_util_event_next();
    TEST_ASSERT(event->type == BLE_BR_HFP_HF_EVENT_VOLUME);
    TEST_ASSERT(event->volume.gain == 2);

    /* The results tell which gain they are of. */
    rc = ble_br_hfp_hf_set_volume(2, 3);
    TEST_ASSERT(rc == 0);
    ble_br_hfp_hf_test_util_verify_tx("AT+VGS=3\r");
    ble_br_hfp_hf_test_util_rx("\r\nOK\r\n");
    ble_br_hfp_hf_test_util_verify_cmd(BLE_BR_HFP_HF_CMD_VOLUME, 0);

    rc = ble_br_hfp_hf_set_mic_gain(2, 15);
    TEST_ASSERT(rc == 0);
    ble_br_hfp_hf_test_util_verify_tx("AT+VGM=15\r");
    ble_br_hfp_hf_test_util_rx("\r\nOK\r\n");
    ble_br_hfp_hf_test_util_verify_cmd(BLE_BR_HFP_HF_CMD_MIC_GAIN, 0);

    ble_br_hfp_hf_test_util_disconnect();

    /*** A gain set as the connection is set up is told once it is up. */
    ble_br_hfp_hf_test_util_rx_open();

    rc = ble_br_hfp_hf_set_mic_gain(2, 0);
    TEST_ASSERT(rc == 0);

    ble_br_hfp_hf_test_spk_gain = 3;
    ble_br_hfp_hf_test_mic_gain = 0;
    ble_br_hfp_hf_test_util_slc(BLE_BR_HFP_HF_TEST_AG_FEAT_S4);

    ble_br_hfp_hf_test_util_verify_no_event();
    ble_br_test_util_verify_tx_none();
    ble_hs_test_util_assert_mbufs_freed(NULL);
}

TEST_CASE_SELF(ble_br_hfp_hf_test_inband_ring)
{
    ble_br_hfp_hf_test_util_init(1);

    /*** An audio gateway with an in-band ring tone: the application is
     * told as the connection comes up.
     */
    ble_br_hfp_hf_test_util_connect(BLE_BR_HFP_HF_TEST_AG_FEAT_INBAND);

    /* The audio gateway changes the setting. */
    ble_br_hfp_hf_test_util_rx("\r\n+BSIR: 0\r\n");
    ble_br_hfp_hf_test_util_verify_inband_ring(0);

    ble_br_hfp_hf_test_util_rx("\r\n+BSIR: 0\r\n");
    ble_br_hfp_hf_test_util_verify_no_event();

    ble_br_hfp_hf_test_util_rx("\r\n+BSIR : 1\r\n");
    ble_br_hfp_hf_test_util_verify_inband_ring(1);

    ble_br_hfp_hf_test_util_rx("\r\n+BSIR:0\r\n");
    ble_br_hfp_hf_test_util_verify_inband_ring(0);

    /* Malformed settings. */
    ble_br_hfp_hf_test_util_rx("\r\n+BSIR: 2\r\n");
    ble_br_hfp_hf_test_util_rx("\r\n+BSIR:\r\n");
    ble_br_hfp_hf_test_util_rx("\r\n+BSIR\r\n");
    ble_br_hfp_hf_test_util_rx("\r\n+BSIR 1\r\n");
    ble_br_hfp_hf_test_util_verify_no_event();

    ble_br_hfp_hf_test_util_disconnect();

    /*** An audio gateway without one, which turns it on later. */
    ble_br_hfp_hf_test_util_connect(BLE_BR_HFP_HF_TEST_AG_FEAT_S4);

    ble_br_hfp_hf_test_util_rx("\r\n+BSIR: 0\r\n");
    ble_br_hfp_hf_test_util_verify_no_event();

    ble_br_hfp_hf_test_util_rx("\r\n+BSIR: 1\r\n");
    ble_br_hfp_hf_test_util_verify_inband_ring(1);

    ble_br_hfp_hf_test_util_disconnect();

    /*** The audio gateway turns it on as the connection is set up: the
     * application is told with the connection.
     */
    ble_br_hfp_hf_test_util_rx_open();
    ble_br_hfp_hf_test_util_verify_tx_brsf();
    ble_br_hfp_hf_test_util_rx("\r\n+BRSF: 2049\r\n\r\n+BSIR: 1\r\n\r\nOK\r\n");
    ble_br_hfp_hf_test_util_verify_no_event();

    ble_br_hfp_hf_test_util_slc_indicators();
    ble_br_hfp_hf_test_util_slc_done(2049 | BLE_BR_HFP_HF_TEST_AG_INBAND);

    ble_br_hfp_hf_test_util_verify_no_event();
    ble_br_test_util_verify_tx_none();
    ble_hs_test_util_assert_mbufs_freed(NULL);
}

TEST_CASE_SELF(ble_br_hfp_hf_test_cme_error)
{
    const struct ble_br_hfp_hf_event *event;
    int rc;

    ble_br_hfp_hf_test_util_init(1);

    /*** An audio gateway with extended error result codes is asked for
     * them.
     */
    ble_br_hfp_hf_test_util_connect(BLE_BR_HFP_HF_TEST_AG_FEAT_EXT_ERR);

    /* The reason of a refusal comes with it. */
    rc = ble_br_hfp_hf_hangup(2);
    TEST_ASSERT(rc == 0);
    ble_br_hfp_hf_test_util_verify_tx("AT+CHUP\r");
    ble_br_hfp_hf_test_util_rx("\r\n+CME ERROR: 3\r\n");

    event = ble_br_hfp_hf_test_util_event_next();
    TEST_ASSERT(event->type == BLE_BR_HFP_HF_EVENT_CMD_COMPLETE);
    TEST_ASSERT(event->cmd_complete.status == BLE_HS_EREJECT);
    TEST_ASSERT(event->cmd_complete.has_cme_error);
    TEST_ASSERT(event->cmd_complete.cme_error == 3);

    rc = ble_br_hfp_hf_answer(2);
    TEST_ASSERT(rc == 0);
    ble_br_hfp_hf_test_util_verify_tx("ATA\r");
    ble_br_hfp_hf_test_util_rx("\r\n+CME ERROR:0\r\n");

    event = ble_br_hfp_hf_test_util_event_next();
    TEST_ASSERT(event->type == BLE_BR_HFP_HF_EVENT_CMD_COMPLETE);
    TEST_ASSERT(event->cmd_complete.status == BLE_HS_EREJECT);
    TEST_ASSERT(event->cmd_complete.has_cme_error);
    TEST_ASSERT(event->cmd_complete.cme_error == 0);

    /* No reason, or one that is not a number. */
    rc = ble_br_hfp_hf_answer(2);
    TEST_ASSERT(rc == 0);
    ble_br_hfp_hf_test_util_verify_tx("ATA\r");
    ble_br_hfp_hf_test_util_rx("\r\nERROR\r\n");
    ble_br_hfp_hf_test_util_verify_cmd_complete(BLE_HS_EREJECT);

    rc = ble_br_hfp_hf_answer(2);
    TEST_ASSERT(rc == 0);
    ble_br_hfp_hf_test_util_verify_tx("ATA\r");
    ble_br_hfp_hf_test_util_rx("\r\n+CME ERROR: SIM failure\r\n");
    ble_br_hfp_hf_test_util_verify_cmd_complete(BLE_HS_EREJECT);

    rc = ble_br_hfp_hf_answer(2);
    TEST_ASSERT(rc == 0);
    ble_br_hfp_hf_test_util_verify_tx("ATA\r");
    ble_br_hfp_hf_test_util_rx("\r\n+CME ERROR\r\n");
    ble_br_hfp_hf_test_util_verify_cmd_complete(BLE_HS_EREJECT);

    /* A command the audio gateway accepts has none. */
    rc = ble_br_hfp_hf_answer(2);
    TEST_ASSERT(rc == 0);
    ble_br_hfp_hf_test_util_verify_tx("ATA\r");
    ble_br_hfp_hf_test_util_rx("\r\nOK\r\n");
    ble_br_hfp_hf_test_util_verify_cmd_complete(0);

    ble_br_hfp_hf_test_util_disconnect();

    /*** The audio gateway refuses to send them. */
    ble_br_hfp_hf_test_util_rx_open();
    ble_br_hfp_hf_test_util_verify_tx_brsf();
    ble_br_hfp_hf_test_util_rx("\r\n+BRSF: 2305\r\n\r\nOK\r\n");
    ble_br_hfp_hf_test_util_slc_indicators();

    ble_br_hfp_hf_test_util_verify_connected();
    ble_br_hfp_hf_test_util_verify_tx("AT+CLIP=1\r");
    ble_br_hfp_hf_test_util_rx("\r\nOK\r\n");
    ble_br_hfp_hf_test_util_verify_tx("AT+CMEE=1\r");
    ble_br_hfp_hf_test_util_rx("\r\nERROR\r\n");

    ble_br_hfp_hf_test_util_verify_no_event();
    ble_br_test_util_verify_tx_none();
    ble_hs_test_util_assert_mbufs_freed(NULL);
}

TEST_CASE_SELF(ble_br_hfp_hf_test_audio_fallback)
{
    uint16_t opcode;
    int rc;
    int i;

    ble_br_hfp_hf_test_util_init(1);
    ble_br_hfp_hf_test_util_connect(BLE_BR_HFP_HF_TEST_AG_FEAT_S4);

    opcode = BLE_BR_TEST_UTIL_LC_OPCODE(BLE_HCI_OCF_SETUP_SYNCH_CONN);

    /*** The audio gateway takes the fourth setting. */
    ble_br_hfp_hf_test_util_audio_setup(BLE_BR_HFP_HF_TEST_S4);
    ble_br_hfp_hf_test_util_rx_setup_retry(BLE_ERR_UNSUPP_REM_FEATURE,
                                           BLE_BR_HFP_HF_TEST_S3);

    /* One request at a time. */
    rc = ble_br_hfp_hf_audio_connect(2);
    TEST_ASSERT(rc == BLE_HS_EALREADY);

    ble_br_hfp_hf_test_util_rx_setup_retry(BLE_ERR_UNSUPP_LMP_LL_PARM,
                                           BLE_BR_HFP_HF_TEST_S2);
    ble_br_hfp_hf_test_util_rx_setup_retry(BLE_ERR_CONN_REJ_RESOURCES,
                                           BLE_BR_HFP_HF_TEST_S1);

    ble_br_hfp_hf_test_util_rx_audio_up(BLE_HCI_LINK_TYPE_ESCO);
    TEST_ASSERT(ble_hs_test_util_hci_out_first() == NULL);
    ble_br_hfp_hf_test_util_rx_audio_disconnect();

    /*** The audio gateway takes none: the application is told once. */
    ble_br_hfp_hf_test_util_audio_setup(BLE_BR_HFP_HF_TEST_S4);
    ble_br_hfp_hf_test_util_rx_setup_retry(BLE_ERR_UNSUPPORTED, BLE_BR_HFP_HF_TEST_S3);
    ble_br_hfp_hf_test_util_rx_setup_retry(BLE_ERR_SCO_OFFSET, BLE_BR_HFP_HF_TEST_S2);
    ble_br_hfp_hf_test_util_rx_setup_retry(BLE_ERR_SCO_ITVL, BLE_BR_HFP_HF_TEST_S1);
    ble_br_hfp_hf_test_util_rx_setup_retry(BLE_ERR_SCO_AIR_MODE, BLE_BR_HFP_HF_TEST_D1);
    ble_br_hfp_hf_test_util_rx_setup_retry(BLE_ERR_INV_LMP_LL_PARM,
                                           BLE_BR_HFP_HF_TEST_D0);

    ble_br_hfp_hf_test_util_rx_setup_fail(BLE_ERR_UNSPECIFIED);
    ble_br_hfp_hf_test_util_verify_audio_fail(BLE_HS_HCI_ERR(BLE_ERR_UNSPECIFIED));
    TEST_ASSERT(ble_hs_test_util_hci_out_first() == NULL);
    ble_br_hfp_hf_test_util_verify_no_event();

    /*** A failure the settings are not the cause of is final. */
    ble_br_hfp_hf_test_util_audio_setup(BLE_BR_HFP_HF_TEST_S4);

    ble_br_hfp_hf_test_util_rx_setup_fail(BLE_ERR_CONN_ACCEPT_TMO);
    ble_br_hfp_hf_test_util_verify_audio_fail(BLE_HS_HCI_ERR(BLE_ERR_CONN_ACCEPT_TMO));
    TEST_ASSERT(ble_hs_test_util_hci_out_first() == NULL);

    ble_br_hfp_hf_test_util_audio_setup(BLE_BR_HFP_HF_TEST_S4);
    ble_br_hfp_hf_test_util_rx_setup_retry(BLE_ERR_UNSPECIFIED, BLE_BR_HFP_HF_TEST_S3);

    ble_br_hfp_hf_test_util_rx_setup_fail(BLE_ERR_PAGE_TMO);
    ble_br_hfp_hf_test_util_verify_audio_fail(BLE_HS_HCI_ERR(BLE_ERR_PAGE_TMO));
    TEST_ASSERT(ble_hs_test_util_hci_out_first() == NULL);

    /*** The controller refuses settings as it is asked for them. */
    ble_hs_test_util_hci_ack_set(opcode, BLE_ERR_UNSUPPORTED);
    ble_hs_test_util_hci_ack_append(opcode, BLE_ERR_INV_HCI_CMD_PARMS);
    ble_hs_test_util_hci_ack_append(opcode, 0);

    rc = ble_br_hfp_hf_audio_connect(2);
    TEST_ASSERT_FATAL(rc == 0);
    ble_br_hfp_hf_test_util_verify_tx_setup(BLE_BR_HFP_HF_TEST_S4);
    ble_br_hfp_hf_test_util_verify_tx_setup(BLE_BR_HFP_HF_TEST_S3);
    ble_br_hfp_hf_test_util_verify_tx_setup(BLE_BR_HFP_HF_TEST_S2);
    TEST_ASSERT(ble_hs_test_util_hci_out_first() == NULL);

    /* And again after the audio gateway refused one. */
    ble_hs_test_util_hci_ack_set(opcode, BLE_ERR_UNSUPPORTED);
    ble_hs_test_util_hci_ack_append(opcode, 0);

    ble_br_hfp_hf_test_util_rx_setup_fail(BLE_ERR_UNSUPP_REM_FEATURE);
    ble_br_hfp_hf_test_util_verify_tx_setup(BLE_BR_HFP_HF_TEST_S1);
    ble_br_hfp_hf_test_util_verify_tx_setup(BLE_BR_HFP_HF_TEST_D1);
    TEST_ASSERT(ble_hs_test_util_hci_out_first() == NULL);
    ble_br_hfp_hf_test_util_verify_no_event();

    ble_br_hfp_hf_test_util_rx_audio_up(BLE_HCI_LINK_TYPE_SCO);
    ble_br_hfp_hf_test_util_rx_audio_disconnect();

    /* The last one is refused for another reason. */
    ble_br_hfp_hf_test_util_audio_setup(BLE_BR_HFP_HF_TEST_S4);

    ble_hs_test_util_hci_ack_set(opcode, BLE_ERR_UNSUPPORTED);
    ble_hs_test_util_hci_ack_append(opcode, BLE_ERR_CMD_DISALLOWED);

    ble_br_hfp_hf_test_util_rx_setup_fail(BLE_ERR_UNSUPP_REM_FEATURE);
    ble_br_hfp_hf_test_util_verify_tx_setup(BLE_BR_HFP_HF_TEST_S3);
    ble_br_hfp_hf_test_util_verify_tx_setup(BLE_BR_HFP_HF_TEST_S2);
    TEST_ASSERT(ble_hs_test_util_hci_out_first() == NULL);
    ble_br_hfp_hf_test_util_verify_audio_fail(BLE_HS_HCI_ERR(BLE_ERR_CMD_DISALLOWED));

    /*** The controller refuses them all: the request fails at once. */
    ble_hs_test_util_hci_ack_set(opcode, BLE_ERR_UNSUPPORTED);
    for (i = BLE_BR_HFP_HF_TEST_S3; i <= BLE_BR_HFP_HF_TEST_D0; i++) {
        ble_hs_test_util_hci_ack_append(opcode, BLE_ERR_UNSUPPORTED);
    }

    rc = ble_br_hfp_hf_audio_connect(2);
    TEST_ASSERT(rc == BLE_HS_HCI_ERR(BLE_ERR_UNSUPPORTED));
    for (i = BLE_BR_HFP_HF_TEST_S4; i <= BLE_BR_HFP_HF_TEST_D0; i++) {
        ble_br_hfp_hf_test_util_verify_tx_setup(i);
    }
    TEST_ASSERT(ble_hs_test_util_hci_out_first() == NULL);

    /* Or the first one, for another reason. */
    ble_hs_test_util_hci_ack_set(opcode, BLE_ERR_CMD_DISALLOWED);
    rc = ble_br_hfp_hf_audio_connect(2);
    TEST_ASSERT(rc == BLE_HS_HCI_ERR(BLE_ERR_CMD_DISALLOWED));
    ble_br_hfp_hf_test_util_verify_tx_setup(BLE_BR_HFP_HF_TEST_S4);
    TEST_ASSERT(ble_hs_test_util_hci_out_first() == NULL);
    ble_br_hfp_hf_test_util_verify_no_event();

    /*** An audio gateway without the eSCO S4 settings: from S3 on. */
    ble_br_hfp_hf_test_util_disconnect();
    ble_br_hfp_hf_test_util_connect(BLE_BR_HFP_HF_TEST_AG_FEAT_NO_S4);

    ble_br_hfp_hf_test_util_audio_setup(BLE_BR_HFP_HF_TEST_S3);
    ble_br_hfp_hf_test_util_rx_setup_retry(BLE_ERR_UNSPECIFIED, BLE_BR_HFP_HF_TEST_S2);
    ble_br_hfp_hf_test_util_rx_audio_up(BLE_HCI_LINK_TYPE_ESCO);
    ble_br_hfp_hf_test_util_rx_audio_disconnect();

    ble_br_hfp_hf_test_util_verify_no_event();
    ble_br_test_util_verify_tx_none();
    ble_hs_test_util_assert_mbufs_freed(NULL);
}

TEST_CASE_SELF(ble_br_hfp_hf_test_audio_fallback_min)
{
    /* A SCO link with HV1 packets, the only ones the controller has. */
    static const struct ble_br_sco_params params_sco = {
        .voice_setting = BLE_HCI_VOICE_SETTING_PCM16_CVSD,
        .max_latency = BLE_HCI_SYNCH_LATENCY_DONT_CARE,
        .retrans_effort = BLE_HCI_SYNCH_RETRANS_DONT_CARE,
        .pkt_type = BLE_HCI_SYNCH_PKT_HV1 | BLE_BR_HFP_HF_TEST_PKT_NO_EDR,
    };

    /* A controller without EDR eSCO and without HV3 packets. */
    ble_br_hfp_hf_test_util_init_features(1, ble_br_hfp_hf_test_features_min);
    ble_br_hfp_hf_test_util_connect(BLE_BR_HFP_HF_TEST_AG_FEAT_S4);

    /*** Only the settings the controller has are asked for. */
    ble_br_hfp_hf_test_util_audio_setup(BLE_BR_HFP_HF_TEST_S1);
    ble_br_hfp_hf_test_util_rx_setup_retry(BLE_ERR_UNSPECIFIED, BLE_BR_HFP_HF_TEST_D0);

    ble_br_hfp_hf_test_util_rx_setup_fail(BLE_ERR_UNSPECIFIED);
    ble_br_hfp_hf_test_util_verify_audio_fail(BLE_HS_HCI_ERR(BLE_ERR_UNSPECIFIED));
    TEST_ASSERT(ble_hs_test_util_hci_out_first() == NULL);

    /*** And only its packet types are accepted. */
    ble_br_hfp_hf_test_util_rx_audio(BLE_HCI_LINK_TYPE_ESCO,
                                     &ble_br_hfp_hf_test_params_esco_no_edr);
    ble_br_hfp_hf_test_util_rx_audio_disconnect();

    ble_br_hfp_hf_test_util_rx_audio(BLE_HCI_LINK_TYPE_SCO, &params_sco);
    ble_br_hfp_hf_test_util_rx_audio_disconnect();

    ble_br_hfp_hf_test_util_verify_no_event();
    ble_br_test_util_verify_tx_none();
    ble_hs_test_util_assert_mbufs_freed(NULL);
}

TEST_CASE_SELF(ble_br_hfp_hf_test_audio_abort)
{
    uint8_t param_len;
    uint8_t *param;
    int rc;

    ble_br_hfp_hf_test_util_init(1);

    /*** The service level connection ends as the audio connection of the
     * audio gateway is set up: the audio connection is ended as it comes
     * up, and the application is not told about it.
     */
    ble_br_hfp_hf_test_util_connect(BLE_BR_HFP_HF_TEST_AG_FEAT_S4);

    ble_br_test_util_ack_set(BLE_HCI_OCF_ACCEPT_SYNCH_CONN_REQ, 0);
    ble_br_test_util_rx_conn_request(ble_br_hfp_hf_test_addr, BLE_HCI_LINK_TYPE_ESCO);
    ble_br_test_util_verify_tx_accept_synch_conn(ble_br_hfp_hf_test_addr,
                                                 &ble_br_hfp_hf_test_params_esco);

    ble_br_hfp_hf_test_util_disconnect();
    TEST_ASSERT(ble_hs_test_util_hci_out_first() == NULL);

    ble_br_hfp_hf_test_util_rx_audio_orphan();

    /* The next audio connection is taken. */
    ble_br_hfp_hf_test_util_connect(BLE_BR_HFP_HF_TEST_AG_FEAT_S4);
    ble_br_hfp_hf_test_util_rx_audio(BLE_HCI_LINK_TYPE_ESCO,
                                     &ble_br_hfp_hf_test_params_esco);
    ble_br_hfp_hf_test_util_rx_audio_disconnect();

    /*** The same, and the audio connection fails to come up. */
    ble_br_test_util_ack_set(BLE_HCI_OCF_ACCEPT_SYNCH_CONN_REQ, 0);
    ble_br_test_util_rx_conn_request(ble_br_hfp_hf_test_addr, BLE_HCI_LINK_TYPE_ESCO);
    ble_br_test_util_verify_tx_accept_synch_conn(ble_br_hfp_hf_test_addr,
                                                 &ble_br_hfp_hf_test_params_esco);

    ble_br_hfp_hf_test_util_disconnect();

    ble_br_hfp_hf_test_util_rx_setup_fail(BLE_ERR_CONN_ACCEPT_TMO);
    TEST_ASSERT(ble_hs_test_util_hci_out_first() == NULL);
    ble_br_hfp_hf_test_util_verify_no_event();

    /*** No audio connection without a service level connection. */
    ble_br_test_util_ack_set(BLE_HCI_OCF_REJECT_SYNCH_CONN_REQ, 0);
    ble_br_test_util_rx_conn_request(ble_br_hfp_hf_test_addr, BLE_HCI_LINK_TYPE_ESCO);
    param = ble_hs_test_util_hci_verify_tx(
        BLE_HCI_OGF_LINK_CTRL, BLE_HCI_OCF_REJECT_SYNCH_CONN_REQ, &param_len);
    TEST_ASSERT(memcmp(param, ble_br_hfp_hf_test_addr, BLE_DEV_ADDR_LEN) == 0);
    TEST_ASSERT(ble_hs_test_util_hci_out_first() == NULL);

    /* Nor as one is set up. */
    ble_br_hfp_hf_test_util_rx_open();
    ble_br_hfp_hf_test_util_verify_tx_brsf();

    ble_br_test_util_ack_set(BLE_HCI_OCF_REJECT_SYNCH_CONN_REQ, 0);
    ble_br_test_util_rx_conn_request(ble_br_hfp_hf_test_addr, BLE_HCI_LINK_TYPE_SCO);
    param = ble_hs_test_util_hci_verify_tx(
        BLE_HCI_OGF_LINK_CTRL, BLE_HCI_OCF_REJECT_SYNCH_CONN_REQ, &param_len);
    TEST_ASSERT(memcmp(param, ble_br_hfp_hf_test_addr, BLE_DEV_ADDR_LEN) == 0);

    ble_br_hfp_hf_test_util_slc_rest(BLE_BR_HFP_HF_TEST_AG_FEAT_S4);

    /*** The service level connection ends as the host sets the audio
     * connection up: no other setting is tried.
     */
    ble_br_hfp_hf_test_util_audio_setup(BLE_BR_HFP_HF_TEST_S4);
    ble_br_hfp_hf_test_util_rx_setup_retry(BLE_ERR_UNSUPP_REM_FEATURE,
                                           BLE_BR_HFP_HF_TEST_S3);

    ble_br_hfp_hf_test_util_disconnect_audio_pending();

    ble_br_hfp_hf_test_util_rx_setup_fail(BLE_ERR_UNSUPP_REM_FEATURE);
    TEST_ASSERT(ble_hs_test_util_hci_out_first() == NULL);
    ble_br_hfp_hf_test_util_verify_no_event();

    /* The same, and the audio connection comes up. */
    ble_br_hfp_hf_test_util_connect(BLE_BR_HFP_HF_TEST_AG_FEAT_S4);
    ble_br_hfp_hf_test_util_audio_setup(BLE_BR_HFP_HF_TEST_S4);

    ble_br_hfp_hf_test_util_disconnect_audio_pending();
    ble_br_hfp_hf_test_util_rx_audio_orphan();

    /*** The audio gateway closes the link meanwhile. */
    ble_br_hfp_hf_test_util_connect(BLE_BR_HFP_HF_TEST_AG_FEAT_S4);
    ble_br_hfp_hf_test_util_audio_setup(BLE_BR_HFP_HF_TEST_S4);

    ble_br_test_util_rfcomm_rx(
        &ble_br_hfp_hf_test_chan,
        BLE_BR_TEST_UTIL_RFCOMM_ADDR(ble_br_hfp_hf_test_dlci, 1),
        BLE_BR_TEST_UTIL_RFCOMM_DISC | BLE_BR_TEST_UTIL_RFCOMM_PF, -1, NULL, 0);
    ble_br_test_util_tx_queue_clear();
    ble_br_hfp_hf_test_util_verify_audio_fail(BLE_HS_ENOTCONN);
    ble_br_hfp_hf_test_util_verify_event(BLE_BR_HFP_HF_EVENT_DISCONNECT);
    ble_br_hfp_hf_test_util_verify_no_event();

    ble_br_hfp_hf_test_util_rx_audio_orphan();

    ble_hs_test_util_hci_rx_disconn_complete_event(2, 0, BLE_ERR_CONN_SPVN_TMO);
    ble_br_test_util_tx_queue_clear();
    ble_br_test_util_gap_event_next();
    ble_br_test_util_create_conn(2, ble_br_hfp_hf_test_addr, 1);

    /*** The application gives the audio back as the host sets it up: no
     * other setting is tried.
     */
    ble_br_hfp_hf_test_util_connect(BLE_BR_HFP_HF_TEST_AG_FEAT_S4);
    ble_br_hfp_hf_test_util_audio_setup(BLE_BR_HFP_HF_TEST_S4);

    rc = ble_br_hfp_hf_audio_disconnect(2);
    TEST_ASSERT(rc == 0);
    TEST_ASSERT(ble_hs_test_util_hci_out_first() == NULL);
    ble_br_hfp_hf_test_util_verify_no_event();

    ble_br_hfp_hf_test_util_rx_setup_fail(BLE_ERR_UNSUPP_REM_FEATURE);
    ble_br_hfp_hf_test_util_verify_audio_fail(
        BLE_HS_HCI_ERR(BLE_ERR_UNSUPP_REM_FEATURE));
    TEST_ASSERT(ble_hs_test_util_hci_out_first() == NULL);

    /* The same, and the audio connection comes up: it is ended. */
    ble_br_hfp_hf_test_util_audio_setup(BLE_BR_HFP_HF_TEST_S4);

    rc = ble_br_hfp_hf_audio_disconnect(2);
    TEST_ASSERT(rc == 0);

    ble_hs_test_util_hci_ack_set_disconnect(0);
    ble_br_test_util_rx_synch_conn_cmp(0, BLE_BR_HFP_HF_TEST_SCO_HANDLE,
                                       ble_br_hfp_hf_test_addr,
                                       BLE_HCI_LINK_TYPE_ESCO);
    ble_hs_test_util_hci_verify_tx_disconnect(BLE_BR_HFP_HF_TEST_SCO_HANDLE,
                                              BLE_ERR_REM_USER_CONN_TERM);
    ble_br_hfp_hf_test_util_verify_audio_fail(BLE_HS_EDONE);

    ble_hs_test_util_hci_rx_disconn_complete_event(BLE_BR_HFP_HF_TEST_SCO_HANDLE,
                                                   0, BLE_ERR_CONN_TERM_LOCAL);
    ble_br_hfp_hf_test_util_verify_no_event();

    rc = ble_br_hfp_hf_audio_disconnect(2);
    TEST_ASSERT(rc == BLE_HS_ENOTCONN);

    /* The application may take the audio again. */
    ble_br_hfp_hf_test_util_audio_setup(BLE_BR_HFP_HF_TEST_S4);
    ble_br_hfp_hf_test_util_rx_audio_up(BLE_HCI_LINK_TYPE_ESCO);
    ble_br_hfp_hf_test_util_rx_audio_disconnect();

    ble_br_hfp_hf_test_util_verify_no_event();
    ble_br_test_util_verify_tx_none();
    ble_hs_test_util_assert_mbufs_freed(NULL);
}

#if MYNEWT_VAL(BLE_BREDR_HFP_HF_WBS)
TEST_CASE_SELF(ble_br_hfp_hf_test_wbs_slc)
{
    int rc;

    ble_br_hfp_hf_test_util_init(1);

    /*** An audio gateway with codec negotiation gets the codecs. */
    ble_br_hfp_hf_test_util_rx_open();

    ble_br_hfp_hf_test_util_verify_tx(BLE_BR_HFP_HF_TEST_BRSF_WBS);
    ble_br_hfp_hf_test_util_rx("\r\n+BRSF: 2561\r\n");
    ble_br_test_util_verify_tx_none();
    ble_br_hfp_hf_test_util_rx("\r\nOK\r\n");

    ble_br_hfp_hf_test_util_verify_tx("AT+BAC=1,2\r");
    ble_br_test_util_verify_tx_none();
    ble_br_hfp_hf_test_util_rx("\r\nOK\r\n");

    ble_br_hfp_hf_test_util_verify_tx("AT+CIND=?\r");
    ble_br_hfp_hf_test_util_verify_no_event();

    rc = ble_br_hfp_hf_disconnect(2);
    TEST_ASSERT(rc == 0);
    ble_br_hfp_hf_test_util_verify_connect(BLE_HS_EDONE);
    ble_br_hfp_hf_test_util_verify_tx_close();

    /*** An audio gateway without codec negotiation gets none. */
    ble_br_hfp_hf_test_util_rx_open();
    ble_br_hfp_hf_test_util_verify_tx(BLE_BR_HFP_HF_TEST_BRSF_WBS);
    ble_br_hfp_hf_test_util_rx("\r\n+BRSF: 2049\r\n\r\nOK\r\n");
    ble_br_hfp_hf_test_util_verify_tx("AT+CIND=?\r");

    ble_br_hfp_hf_test_util_verify_no_event();
    ble_br_test_util_verify_tx_none();
    ble_hs_test_util_assert_mbufs_freed(NULL);
}

TEST_CASE_SELF(ble_br_hfp_hf_test_wbs_codec)
{
    int rc;

    ble_br_hfp_hf_test_util_init(1);
    ble_br_hfp_hf_test_util_connect(BLE_BR_HFP_HF_TEST_AG_FEAT_CODEC);

    /*** No codec selected yet: CVSD. */
    ble_br_hfp_hf_test_util_rx_audio(BLE_HCI_LINK_TYPE_ESCO,
                                     &ble_br_hfp_hf_test_params_esco);
    ble_br_hfp_hf_test_util_rx_audio_disconnect();

    /*** The audio gateway selects mSBC. */
    ble_br_hfp_hf_test_util_rx("\r\n+BCS: 2\r\n");
    ble_br_hfp_hf_test_util_verify_tx("AT+BCS=2\r");
    ble_br_hfp_hf_test_util_rx("\r\nOK\r\n");
    ble_br_hfp_hf_test_util_verify_no_event();

    /* Transparent data, over a SCO link as well. */
    ble_br_hfp_hf_test_util_rx_audio(BLE_HCI_LINK_TYPE_SCO,
                                     &ble_br_hfp_hf_test_params_msbc_sco);
    ble_br_hfp_hf_test_util_rx_audio_disconnect();

    ble_br_hfp_hf_test_util_rx_audio(BLE_HCI_LINK_TYPE_ESCO,
                                     &ble_br_hfp_hf_test_params_msbc);
    ble_br_hfp_hf_test_util_rx_audio_disconnect();

    /* The selection stays for the next audio connection. */
    ble_br_hfp_hf_test_util_rx_audio(BLE_HCI_LINK_TYPE_ESCO,
                                     &ble_br_hfp_hf_test_params_msbc);
    ble_br_hfp_hf_test_util_rx_audio_disconnect();

    /*** The audio gateway selects a codec the host does not have. */
    ble_br_hfp_hf_test_util_rx("\r\n+BCS: 3\r\n");
    ble_br_hfp_hf_test_util_verify_tx("AT+BAC=1,2\r");
    ble_br_hfp_hf_test_util_rx("\r\nOK\r\n");

    ble_br_hfp_hf_test_util_rx("\r\n+BCS: 0\r\n");
    ble_br_hfp_hf_test_util_verify_tx("AT+BAC=1,2\r");
    ble_br_hfp_hf_test_util_rx("\r\nOK\r\n");
    ble_br_hfp_hf_test_util_verify_no_event();

    /*** The audio gateway selects CVSD. */
    ble_br_hfp_hf_test_util_rx("\r\n+BCS:1\r\n");
    ble_br_hfp_hf_test_util_verify_tx("AT+BCS=1\r");
    ble_br_hfp_hf_test_util_rx("\r\nOK\r\n");

    ble_br_hfp_hf_test_util_rx_audio(BLE_HCI_LINK_TYPE_ESCO,
                                     &ble_br_hfp_hf_test_params_esco);
    ble_br_hfp_hf_test_util_rx_audio_disconnect();

    /*** The selection is confirmed once the command before it is done. */
    rc = ble_br_hfp_hf_answer(2);
    TEST_ASSERT(rc == 0);
    ble_br_hfp_hf_test_util_verify_tx("ATA\r");

    ble_br_hfp_hf_test_util_rx("\r\n+BCS: 2\r\n");
    ble_br_test_util_verify_tx_none();

    ble_br_hfp_hf_test_util_rx("\r\nOK\r\n");
    ble_br_hfp_hf_test_util_verify_cmd_complete(0);
    ble_br_hfp_hf_test_util_verify_tx("AT+BCS=2\r");

    /* The application is not told about a command that is not its. */
    ble_br_hfp_hf_test_util_rx("\r\nOK\r\n");
    ble_br_hfp_hf_test_util_verify_no_event();

    /*** The selection is forgotten with the service level connection. */
    rc = ble_br_hfp_hf_disconnect(2);
    TEST_ASSERT(rc == 0);
    ble_br_hfp_hf_test_util_verify_event(BLE_BR_HFP_HF_EVENT_DISCONNECT);
    ble_br_hfp_hf_test_util_verify_tx_close();

    ble_br_hfp_hf_test_util_connect(BLE_BR_HFP_HF_TEST_AG_FEAT_CODEC);

    ble_br_hfp_hf_test_util_rx_audio(BLE_HCI_LINK_TYPE_ESCO,
                                     &ble_br_hfp_hf_test_params_esco);
    ble_br_hfp_hf_test_util_rx_audio_disconnect();

    /*** An audio gateway without codec negotiation selects nothing. */
    rc = ble_br_hfp_hf_disconnect(2);
    TEST_ASSERT(rc == 0);
    ble_br_hfp_hf_test_util_verify_event(BLE_BR_HFP_HF_EVENT_DISCONNECT);
    ble_br_hfp_hf_test_util_verify_tx_close();

    ble_br_hfp_hf_test_util_connect(BLE_BR_HFP_HF_TEST_AG_FEAT_S4);

    ble_br_hfp_hf_test_util_rx("\r\n+BCS: 2\r\n");
    ble_br_test_util_verify_tx_none();

    ble_br_hfp_hf_test_util_rx_audio(BLE_HCI_LINK_TYPE_ESCO,
                                     &ble_br_hfp_hf_test_params_esco);
    ble_br_hfp_hf_test_util_rx_audio_disconnect();

    ble_br_hfp_hf_test_util_verify_no_event();
    ble_br_test_util_verify_tx_none();
    ble_hs_test_util_assert_mbufs_freed(NULL);
}

TEST_CASE_SELF(ble_br_hfp_hf_test_wbs_audio_connect)
{
    const struct ble_br_hfp_hf_event *event;
    int rc;

    ble_br_hfp_hf_test_util_init(1);
    ble_br_hfp_hf_test_util_connect(BLE_BR_HFP_HF_TEST_AG_FEAT_CODEC);

    /*** The audio gateway is asked to set the audio connection up. */
    rc = ble_br_hfp_hf_audio_connect(2);
    TEST_ASSERT(rc == 0);
    ble_br_hfp_hf_test_util_verify_tx("AT+BCC\r");
    TEST_ASSERT(ble_hs_test_util_hci_out_first() == NULL);

    ble_br_hfp_hf_test_util_rx("\r\nOK\r\n");
    ble_br_hfp_hf_test_util_verify_no_event();

    /* It selects the codec, then connects. */
    ble_br_hfp_hf_test_util_rx("\r\n+BCS: 2\r\n");
    ble_br_hfp_hf_test_util_verify_tx("AT+BCS=2\r");
    ble_br_hfp_hf_test_util_rx("\r\nOK\r\n");

    ble_br_hfp_hf_test_util_rx_audio(BLE_HCI_LINK_TYPE_ESCO,
                                     &ble_br_hfp_hf_test_params_msbc);

    /* Nothing to ask for while audio is up. */
    rc = ble_br_hfp_hf_audio_connect(2);
    TEST_ASSERT(rc == BLE_HS_EALREADY);
    ble_br_test_util_verify_tx_none();

    ble_br_hfp_hf_test_util_rx_audio_disconnect();

    /*** The audio gateway refuses. */
    rc = ble_br_hfp_hf_audio_connect(2);
    TEST_ASSERT(rc == 0);
    ble_br_hfp_hf_test_util_verify_tx("AT+BCC\r");
    ble_br_hfp_hf_test_util_rx("\r\nERROR\r\n");

    event = ble_br_hfp_hf_test_util_event_next();
    TEST_ASSERT(event->type == BLE_BR_HFP_HF_EVENT_AUDIO_CONNECT);
    TEST_ASSERT(event->audio_connect.status == BLE_HS_EREJECT);
    TEST_ASSERT(event->audio_connect.sco_handle == BLE_HS_CONN_HANDLE_NONE);

    TEST_ASSERT(ble_hs_test_util_hci_out_first() == NULL);
    ble_br_hfp_hf_test_util_verify_no_event();
    ble_br_test_util_verify_tx_none();
    ble_hs_test_util_assert_mbufs_freed(NULL);
}

/**
 * Asks the audio gateway for the audio, which it agrees to.
 */
static void
ble_br_hfp_hf_test_util_audio_connect(void)
{
    int rc;

    rc = ble_br_hfp_hf_audio_connect(2);
    TEST_ASSERT_FATAL(rc == 0);
    ble_br_hfp_hf_test_util_verify_tx("AT+BCC\r");
    ble_br_hfp_hf_test_util_rx("\r\nOK\r\n");
    ble_br_hfp_hf_test_util_verify_no_event();
}

TEST_CASE_SELF(ble_br_hfp_hf_test_wbs_audio_timeout)
{
    const struct ble_br_hfp_hf_event *event;
    int32_t ticks_from_now;
    int32_t timeout_ticks;
    int rc;

    ble_br_hfp_hf_test_util_init(1);
    ble_br_hfp_hf_test_util_connect(BLE_BR_HFP_HF_TEST_AG_FEAT_CODEC);

    timeout_ticks = ble_npl_time_ms_to_ticks32(BLE_BR_HFP_HF_TEST_AUDIO_TIMEOUT_MS);

    /*** The audio gateway agrees, then does nothing. */
    rc = ble_br_hfp_hf_audio_connect(2);
    TEST_ASSERT(rc == 0);
    ble_br_hfp_hf_test_util_verify_tx("AT+BCC\r");

    /* One request at a time, answered or not. */
    rc = ble_br_hfp_hf_audio_connect(2);
    TEST_ASSERT(rc == BLE_HS_EALREADY);

    /* The wait for the audio starts with the answer. */
    ticks_from_now = ble_br_test_util_time_advance(timeout_ticks - 1);
    TEST_ASSERT(ticks_from_now == 1);
    ble_br_hfp_hf_test_util_rx("\r\nOK\r\n");

    ticks_from_now = ble_br_test_util_time_advance(0);
    TEST_ASSERT(ticks_from_now == timeout_ticks);

    rc = ble_br_hfp_hf_audio_connect(2);
    TEST_ASSERT(rc == BLE_HS_EALREADY);
    ble_br_test_util_verify_tx_none();

    /* Almost let the timer expire. */
    ticks_from_now = ble_br_test_util_time_advance(timeout_ticks - 1);
    TEST_ASSERT(ticks_from_now == 1);
    ble_br_hfp_hf_test_util_verify_no_event();

    rc = ble_br_hfp_hf_audio_connect(2);
    TEST_ASSERT(rc == BLE_HS_EALREADY);

    /* Allow the timer to expire. */
    ticks_from_now = ble_br_test_util_time_advance(1);
    TEST_ASSERT(ticks_from_now == BLE_HS_FOREVER);

    event = ble_br_hfp_hf_test_util_event_next();
    TEST_ASSERT(event->type == BLE_BR_HFP_HF_EVENT_AUDIO_CONNECT);
    TEST_ASSERT(event->conn_handle == 2);
    TEST_ASSERT(event->audio_connect.status == BLE_HS_ETIMEOUT);
    TEST_ASSERT(event->audio_connect.sco_handle == BLE_HS_CONN_HANDLE_NONE);
    ble_br_hfp_hf_test_util_verify_no_event();

    /* The service level connection stays. */
    ble_br_test_util_verify_tx_none();
    TEST_ASSERT(ble_hs_test_util_hci_out_first() == NULL);

    /*** The application asks again, and gets the audio. */
    ble_br_hfp_hf_test_util_audio_connect();

    ticks_from_now = ble_br_test_util_time_advance(0);
    TEST_ASSERT(ticks_from_now == timeout_ticks);

    ble_br_hfp_hf_test_util_rx("\r\n+BCS: 2\r\n");
    ble_br_hfp_hf_test_util_verify_tx("AT+BCS=2\r");
    ble_br_hfp_hf_test_util_rx("\r\nOK\r\n");
    ble_br_hfp_hf_test_util_rx_audio(BLE_HCI_LINK_TYPE_ESCO,
                                     &ble_br_hfp_hf_test_params_msbc);

    ticks_from_now = ble_br_test_util_time_advance(timeout_ticks);
    TEST_ASSERT(ticks_from_now == BLE_HS_FOREVER);

    ble_br_hfp_hf_test_util_verify_no_event();
    ble_br_test_util_verify_tx_none();
    ble_hs_test_util_assert_mbufs_freed(NULL);
}

TEST_CASE_SELF(ble_br_hfp_hf_test_wbs_audio_in_time)
{
    const struct ble_br_hfp_hf_event *event;
    int32_t ticks_from_now;
    int32_t timeout_ticks;
    int rc;

    ble_br_hfp_hf_test_util_init(1);
    ble_br_hfp_hf_test_util_connect(BLE_BR_HFP_HF_TEST_AG_FEAT_CODEC);

    timeout_ticks = ble_npl_time_ms_to_ticks32(BLE_BR_HFP_HF_TEST_AUDIO_TIMEOUT_MS);

    /*** The audio comes up just in time. */
    ble_br_hfp_hf_test_util_audio_connect();

    ticks_from_now = ble_br_test_util_time_advance(timeout_ticks - 1);
    TEST_ASSERT(ticks_from_now == 1);

    ble_br_hfp_hf_test_util_rx_audio(BLE_HCI_LINK_TYPE_ESCO,
                                     &ble_br_hfp_hf_test_params_esco);

    /* Ensure timer has been stopped. */
    ticks_from_now = ble_br_test_util_time_advance(1);
    TEST_ASSERT(ticks_from_now == BLE_HS_FOREVER);
    ble_br_hfp_hf_test_util_verify_no_event();

    ble_br_hfp_hf_test_util_rx_audio_disconnect();

    /*** The audio fails to get set up in time. */
    ble_br_hfp_hf_test_util_audio_connect();

    ble_br_test_util_ack_set(BLE_HCI_OCF_ACCEPT_SYNCH_CONN_REQ, 0);
    ble_br_test_util_rx_conn_request(ble_br_hfp_hf_test_addr, BLE_HCI_LINK_TYPE_ESCO);
    ble_br_test_util_verify_tx_accept_synch_conn(ble_br_hfp_hf_test_addr,
                                                 &ble_br_hfp_hf_test_params_esco);
    ble_br_test_util_rx_synch_conn_cmp(BLE_ERR_CONN_ACCEPT_TMO, 0,
                                       ble_br_hfp_hf_test_addr,
                                       BLE_HCI_LINK_TYPE_ESCO);

    event = ble_br_hfp_hf_test_util_event_next();
    TEST_ASSERT(event->type == BLE_BR_HFP_HF_EVENT_AUDIO_CONNECT);
    TEST_ASSERT(event->audio_connect.status == BLE_HS_HCI_ERR(BLE_ERR_CONN_ACCEPT_TMO));

    /* The application is told once. */
    ticks_from_now = ble_br_test_util_time_advance(timeout_ticks);
    TEST_ASSERT(ticks_from_now == BLE_HS_FOREVER);
    ble_br_hfp_hf_test_util_verify_no_event();

    /* It may ask again. */
    rc = ble_br_hfp_hf_audio_connect(2);
    TEST_ASSERT(rc == 0);
    ble_br_hfp_hf_test_util_verify_tx("AT+BCC\r");

    ble_br_test_util_verify_tx_none();
    ble_hs_test_util_assert_mbufs_freed(NULL);
}

TEST_CASE_SELF(ble_br_hfp_hf_test_wbs_audio_timeout_close)
{
    int32_t ticks_from_now;
    int32_t timeout_ticks;

    ble_br_hfp_hf_test_util_init(1);

    timeout_ticks = ble_npl_time_ms_to_ticks32(BLE_BR_HFP_HF_TEST_AUDIO_TIMEOUT_MS);

    /*** We disconnect while the audio is awaited. */
    ble_br_hfp_hf_test_util_connect(BLE_BR_HFP_HF_TEST_AG_FEAT_CODEC);
    ble_br_hfp_hf_test_util_audio_connect();

    /* The application is told the audio does not come. */
    ble_br_hfp_hf_test_util_disconnect_audio_pending();

    /* Ensure timer has been stopped. */
    ticks_from_now = ble_br_test_util_time_advance(timeout_ticks);
    TEST_ASSERT(ticks_from_now == BLE_HS_FOREVER);
    ble_br_hfp_hf_test_util_verify_no_event();

    /*** The audio gateway closes the link while the audio is awaited. */
    ble_br_hfp_hf_test_util_connect(BLE_BR_HFP_HF_TEST_AG_FEAT_CODEC);
    ble_br_hfp_hf_test_util_audio_connect();

    ble_br_test_util_rfcomm_rx(
        &ble_br_hfp_hf_test_chan,
        BLE_BR_TEST_UTIL_RFCOMM_ADDR(ble_br_hfp_hf_test_dlci, 1),
        BLE_BR_TEST_UTIL_RFCOMM_DISC | BLE_BR_TEST_UTIL_RFCOMM_PF, -1, NULL, 0);
    ble_br_test_util_tx_queue_clear();
    ble_br_hfp_hf_test_util_verify_audio_fail(BLE_HS_ENOTCONN);
    ble_br_hfp_hf_test_util_verify_event(BLE_BR_HFP_HF_EVENT_DISCONNECT);

    ticks_from_now = ble_br_test_util_time_advance(timeout_ticks);
    TEST_ASSERT(ticks_from_now == BLE_HS_FOREVER);
    ble_br_hfp_hf_test_util_verify_no_event();

    /*** The request does not outlive the service level connection. */
    ble_hs_test_util_hci_rx_disconn_complete_event(2, 0, BLE_ERR_CONN_SPVN_TMO);
    ble_br_test_util_tx_queue_clear();
    ble_br_test_util_gap_event_next();
    ble_br_test_util_create_conn(2, ble_br_hfp_hf_test_addr, 1);

    ble_br_hfp_hf_test_util_connect(BLE_BR_HFP_HF_TEST_AG_FEAT_CODEC);

    ticks_from_now = ble_br_test_util_time_advance(0);
    TEST_ASSERT(ticks_from_now == BLE_HS_FOREVER);

    ble_br_hfp_hf_test_util_audio_connect();

    ticks_from_now = ble_br_test_util_time_advance(0);
    TEST_ASSERT(ticks_from_now == timeout_ticks);

    ble_br_test_util_verify_tx_none();
    ble_hs_test_util_assert_mbufs_freed(NULL);
}
TEST_CASE_SELF(ble_br_hfp_hf_test_wbs_bac_refused)
{
    ble_br_hfp_hf_test_util_init(1);

    /*** An audio gateway that refuses the codecs of the host gets a
     * connection without codec negotiation.
     */
    ble_br_hfp_hf_test_util_rx_open();
    ble_br_hfp_hf_test_util_verify_tx(BLE_BR_HFP_HF_TEST_BRSF_WBS);
    ble_br_hfp_hf_test_util_rx("\r\n+BRSF: 2561\r\n\r\nOK\r\n");
    ble_br_hfp_hf_test_util_verify_tx("AT+BAC=1,2\r");

    /* A codec it selected meanwhile is forgotten. */
    ble_br_hfp_hf_test_util_rx("\r\n+BCS: 2\r\n");
    ble_br_hfp_hf_test_util_rx("\r\nERROR\r\n");

    ble_br_hfp_hf_test_util_slc_indicators();
    ble_br_hfp_hf_test_util_slc_done(2561);

    /* It selects no codec: CVSD. */
    ble_br_hfp_hf_test_util_rx("\r\n+BCS: 2\r\n");
    ble_br_test_util_verify_tx_none();

    ble_br_hfp_hf_test_util_rx_audio(BLE_HCI_LINK_TYPE_ESCO,
                                     &ble_br_hfp_hf_test_params_esco);
    ble_br_hfp_hf_test_util_rx_audio_disconnect();

    /* The host sets the audio connection up itself. */
    ble_br_hfp_hf_test_util_audio_setup(BLE_BR_HFP_HF_TEST_S4);
    ble_br_test_util_verify_tx_none();
    ble_br_hfp_hf_test_util_rx_audio_up(BLE_HCI_LINK_TYPE_ESCO);
    ble_br_hfp_hf_test_util_rx_audio_disconnect();

    ble_br_hfp_hf_test_util_verify_no_event();
    ble_br_test_util_verify_tx_none();
    ble_hs_test_util_assert_mbufs_freed(NULL);
}

TEST_CASE_SELF(ble_br_hfp_hf_test_wbs_bcs_early)
{
    ble_br_hfp_hf_test_util_init(1);

    /*** The audio gateway selects a codec as the connection is set up: it
     * is answered once the connection is up, before anything else.
     */
    ble_br_hfp_hf_test_util_rx_open();
    ble_br_hfp_hf_test_util_verify_tx(BLE_BR_HFP_HF_TEST_BRSF_WBS);
    ble_br_hfp_hf_test_util_rx("\r\n+BRSF: 2561\r\n\r\nOK\r\n");
    ble_br_hfp_hf_test_util_verify_tx("AT+BAC=1,2\r");
    ble_br_hfp_hf_test_util_rx("\r\nOK\r\n");

    ble_br_hfp_hf_test_util_verify_tx("AT+CIND=?\r");
    ble_br_hfp_hf_test_util_rx("\r\n+BCS: 2\r\n");
    ble_br_test_util_verify_tx_none();
    ble_br_hfp_hf_test_util_rx("\r\nOK\r\n");

    ble_br_hfp_hf_test_util_verify_tx("AT+CIND?\r");
    ble_br_hfp_hf_test_util_rx("\r\nOK\r\n");
    ble_br_hfp_hf_test_util_verify_tx("AT+CMER=3,0,0,1\r");
    ble_br_hfp_hf_test_util_rx("\r\nOK\r\n");

    ble_br_hfp_hf_test_util_verify_connect(0);
    ble_br_hfp_hf_test_util_verify_tx("AT+BCS=2\r");
    ble_br_test_util_verify_tx_none();
    ble_br_hfp_hf_test_util_rx("\r\nOK\r\n");
    ble_br_hfp_hf_test_util_verify_tx("AT+CLIP=1\r");
    ble_br_hfp_hf_test_util_rx("\r\nOK\r\n");
    ble_br_test_util_verify_tx_none();

    ble_br_hfp_hf_test_util_rx_audio(BLE_HCI_LINK_TYPE_ESCO,
                                     &ble_br_hfp_hf_test_params_msbc);
    ble_br_hfp_hf_test_util_rx_audio_disconnect();

    ble_br_hfp_hf_test_util_disconnect();

    /*** The same with a codec the host does not have: the audio gateway is
     * told the ones it has.
     */
    ble_br_hfp_hf_test_util_rx_open();
    ble_br_hfp_hf_test_util_verify_tx(BLE_BR_HFP_HF_TEST_BRSF_WBS);
    ble_br_hfp_hf_test_util_rx("\r\n+BRSF: 2561\r\n\r\nOK\r\n");
    ble_br_hfp_hf_test_util_verify_tx("AT+BAC=1,2\r");
    ble_br_hfp_hf_test_util_rx("\r\n+BCS: 7\r\n\r\nOK\r\n");

    ble_br_hfp_hf_test_util_slc_indicators();

    ble_br_hfp_hf_test_util_verify_connected();
    ble_br_hfp_hf_test_util_verify_tx("AT+BAC=1,2\r");
    ble_br_hfp_hf_test_util_rx("\r\nOK\r\n");
    ble_br_hfp_hf_test_util_verify_tx("AT+CLIP=1\r");
    ble_br_hfp_hf_test_util_rx("\r\nOK\r\n");

    ble_br_hfp_hf_test_util_rx_audio(BLE_HCI_LINK_TYPE_ESCO,
                                     &ble_br_hfp_hf_test_params_esco);
    ble_br_hfp_hf_test_util_rx_audio_disconnect();

    ble_br_hfp_hf_test_util_verify_no_event();
    ble_br_test_util_verify_tx_none();
    ble_hs_test_util_assert_mbufs_freed(NULL);
}

TEST_CASE_SELF(ble_br_hfp_hf_test_wbs_audio_abort)
{
    int32_t ticks_from_now;
    int32_t timeout_ticks;
    int rc;

    ble_br_hfp_hf_test_util_init(1);
    ble_br_hfp_hf_test_util_connect(BLE_BR_HFP_HF_TEST_AG_FEAT_CODEC);

    timeout_ticks = ble_npl_time_ms_to_ticks32(BLE_BR_HFP_HF_TEST_AUDIO_TIMEOUT_MS);

    /*** The service level connection ends as the audio gateway sets up the
     * audio connection it was asked for.
     */
    ble_br_hfp_hf_test_util_audio_connect();

    ble_br_test_util_ack_set(BLE_HCI_OCF_ACCEPT_SYNCH_CONN_REQ, 0);
    ble_br_test_util_rx_conn_request(ble_br_hfp_hf_test_addr, BLE_HCI_LINK_TYPE_ESCO);
    ble_br_test_util_verify_tx_accept_synch_conn(ble_br_hfp_hf_test_addr,
                                                 &ble_br_hfp_hf_test_params_esco);

    ble_br_hfp_hf_test_util_disconnect_audio_pending();

    /* The request is over. */
    ticks_from_now = ble_br_test_util_time_advance(0);
    TEST_ASSERT(ticks_from_now == BLE_HS_FOREVER);

    /* The audio connection is ended as it comes up. */
    ble_br_hfp_hf_test_util_rx_audio_orphan();

    ticks_from_now = ble_br_test_util_time_advance(timeout_ticks);
    TEST_ASSERT(ticks_from_now == BLE_HS_FOREVER);
    ble_br_hfp_hf_test_util_verify_no_event();

    /*** The audio gateway does not answer the request: the application is
     * told, and may ask again.
     */
    ble_br_hfp_hf_test_util_connect(BLE_BR_HFP_HF_TEST_AG_FEAT_CODEC);

    rc = ble_br_hfp_hf_audio_connect(2);
    TEST_ASSERT(rc == 0);
    ble_br_hfp_hf_test_util_verify_tx("AT+BCC\r");

    ble_br_test_util_time_advance(
        ble_npl_time_ms_to_ticks32(BLE_BR_HFP_HF_TEST_CMD_TIMEOUT_MS));
    ble_br_hfp_hf_test_util_verify_audio_fail(BLE_HS_ETIMEOUT);
    ble_br_hfp_hf_test_util_verify_no_event();

    rc = ble_br_hfp_hf_audio_connect(2);
    TEST_ASSERT(rc == 0);
    ble_br_test_util_verify_tx_none();

    /* The answer that comes late is not the one to the next request. */
    ble_br_hfp_hf_test_util_rx("\r\nERROR\r\n");
    ble_br_hfp_hf_test_util_verify_no_event();
    ble_br_hfp_hf_test_util_verify_tx("AT+BCC\r");
    ble_br_hfp_hf_test_util_rx("\r\nOK\r\n");

    ble_br_hfp_hf_test_util_rx_audio(BLE_HCI_LINK_TYPE_ESCO,
                                     &ble_br_hfp_hf_test_params_esco);
    ble_br_hfp_hf_test_util_rx_audio_disconnect();

    ble_br_hfp_hf_test_util_verify_no_event();
    ble_br_test_util_verify_tx_none();
    ble_hs_test_util_assert_mbufs_freed(NULL);
}

#endif

#if MYNEWT_VAL(BLE_BREDR_HFP_HF_ECNR)
TEST_CASE_SELF(ble_br_hfp_hf_test_nrec)
{
    int rc;

    ble_br_hfp_hf_test_util_init(1);

    /*** Nothing to ask before the service level connection is up. */
    rc = ble_br_hfp_hf_nrec_disable(2);
    TEST_ASSERT(rc == BLE_HS_ENOTCONN);

    ble_br_hfp_hf_test_util_rx_open();

    /* Features: echo cancelling and noise reduction, CLI presentation,
     * remote volume control and eSCO S4 settings; codec negotiation with
     * wide band speech.
     */
#if MYNEWT_VAL(BLE_BREDR_HFP_HF_WBS)
    ble_br_hfp_hf_test_util_verify_tx("AT+BRSF=661\r");
#else
    ble_br_hfp_hf_test_util_verify_tx("AT+BRSF=533\r");
#endif
    ble_br_hfp_hf_test_util_rx("\r\n+BRSF: 2051\r\n");

    rc = ble_br_hfp_hf_nrec_disable(2);
    TEST_ASSERT(rc == BLE_HS_ENOTCONN);

    ble_br_hfp_hf_test_util_rx("\r\nOK\r\n");
    ble_br_hfp_hf_test_util_verify_tx("AT+CIND=?\r");

    rc = ble_br_hfp_hf_disconnect(2);
    TEST_ASSERT(rc == 0);
    ble_br_hfp_hf_test_util_verify_connect(BLE_HS_EDONE);
    ble_br_hfp_hf_test_util_verify_tx_close();

    /*** The audio gateway turns them off. */
    ble_br_hfp_hf_test_util_connect(BLE_BR_HFP_HF_TEST_AG_FEAT_ECNR);

    rc = ble_br_hfp_hf_nrec_disable(3);
    TEST_ASSERT(rc == BLE_HS_ENOTCONN);

    rc = ble_br_hfp_hf_nrec_disable(2);
    TEST_ASSERT(rc == 0);
    ble_br_hfp_hf_test_util_verify_tx("AT+NREC=0\r");
    ble_br_hfp_hf_test_util_verify_no_event();

    ble_br_hfp_hf_test_util_rx("\r\nOK\r\n");
    ble_br_hfp_hf_test_util_verify_cmd_complete(0);

    /*** The audio gateway refuses. */
    rc = ble_br_hfp_hf_nrec_disable(2);
    TEST_ASSERT(rc == 0);
    ble_br_hfp_hf_test_util_verify_tx("AT+NREC=0\r");

    ble_br_hfp_hf_test_util_rx("\r\nERROR\r\n");
    ble_br_hfp_hf_test_util_verify_cmd_complete(BLE_HS_EREJECT);

    /*** The command waits for the one before it. */
    rc = ble_br_hfp_hf_answer(2);
    TEST_ASSERT(rc == 0);
    ble_br_hfp_hf_test_util_verify_tx("ATA\r");
    rc = ble_br_hfp_hf_nrec_disable(2);
    TEST_ASSERT(rc == 0);
    ble_br_test_util_verify_tx_none();

    ble_br_hfp_hf_test_util_rx("\r\nOK\r\n");
    ble_br_hfp_hf_test_util_verify_cmd_complete(0);
    ble_br_hfp_hf_test_util_verify_tx("AT+NREC=0\r");

    ble_br_hfp_hf_test_util_rx("\r\nOK\r\n");
    ble_br_hfp_hf_test_util_verify_cmd_complete(0);

    ble_br_hfp_hf_test_util_verify_no_event();
    ble_br_test_util_verify_tx_none();
    ble_hs_test_util_assert_mbufs_freed(NULL);
}

TEST_CASE_SELF(ble_br_hfp_hf_test_nrec_no_ag)
{
    int rc;

    ble_br_hfp_hf_test_util_init(1);

    /*** An audio gateway that does neither is not asked. */
    ble_br_hfp_hf_test_util_connect(BLE_BR_HFP_HF_TEST_AG_FEAT_S4);

    rc = ble_br_hfp_hf_nrec_disable(2);
    TEST_ASSERT(rc == BLE_HS_ENOTSUP);

    ble_br_hfp_hf_test_util_verify_no_event();
    ble_br_test_util_verify_tx_none();
    ble_hs_test_util_assert_mbufs_freed(NULL);
}
#else
TEST_CASE_SELF(ble_br_hfp_hf_test_nrec_off)
{
    int rc;

    ble_br_hfp_hf_test_util_init(1);

    /*** The host does not tell the feature, and asks for nothing. */
    ble_br_hfp_hf_test_util_rx_open();
#if MYNEWT_VAL(BLE_BREDR_HFP_HF_WBS)
    ble_br_hfp_hf_test_util_verify_tx("AT+BRSF=660\r");
#else
    ble_br_hfp_hf_test_util_verify_tx("AT+BRSF=532\r");
#endif
    ble_br_hfp_hf_test_util_slc_rest(BLE_BR_HFP_HF_TEST_AG_FEAT_ECNR);

    rc = ble_br_hfp_hf_nrec_disable(2);
    TEST_ASSERT(rc == BLE_HS_ENOTSUP);

    ble_br_hfp_hf_test_util_verify_no_event();
    ble_br_test_util_verify_tx_none();
    ble_hs_test_util_assert_mbufs_freed(NULL);
}
#endif

/**
 * Has the host ask for a session and a link to the service of the audio
 * gateway, which accepts all but the link itself.
 */
static void
ble_br_hfp_hf_test_util_rx_accept_session(void)
{
    uint8_t pn[8];
    uint16_t len;

    ble_br_hfp_hf_test_dlci = BLE_BR_HFP_HF_TEST_AG_DLCI;
    ble_br_hfp_hf_test_cr = 1;
    ble_br_hfp_hf_test_rx_cnt = 0;

    ble_br_test_util_l2cap_rx_connect_rsp(&ble_br_hfp_hf_test_chan,
                                          ble_br_hfp_hf_test_conn_handle,
                                          BLE_BR_L2CAP_PSM_RFCOMM, 0x0060);

    ble_br_test_util_rfcomm_verify_tx(
        &ble_br_hfp_hf_test_chan, BLE_BR_TEST_UTIL_RFCOMM_ADDR(0, 1),
        BLE_BR_TEST_UTIL_RFCOMM_SABM | BLE_BR_TEST_UTIL_RFCOMM_PF, -1, &len);
    ble_br_test_util_rfcomm_rx(
        &ble_br_hfp_hf_test_chan, BLE_BR_TEST_UTIL_RFCOMM_ADDR(0, 1),
        BLE_BR_TEST_UTIL_RFCOMM_UA | BLE_BR_TEST_UTIL_RFCOMM_PF, -1, NULL, 0);

    /* Parameter negotiation. */
    memset(pn, 0, sizeof pn);
    pn[0] = BLE_BR_HFP_HF_TEST_AG_DLCI;
    pn[1] = 0xf0;
    put_le16(pn + 4, MYNEWT_VAL(BLE_BREDR_RFCOMM_MTU));
    pn[7] = BLE_BR_TEST_UTIL_RFCOMM_CREDITS;
    ble_br_test_util_rfcomm_verify_tx_mcc(
        &ble_br_hfp_hf_test_chan, BLE_BR_TEST_UTIL_RFCOMM_ADDR(0, 1),
        BLE_BR_TEST_UTIL_RFCOMM_MCC(BLE_BR_TEST_UTIL_RFCOMM_MCC_PN, 1), pn,
        sizeof pn);

    pn[1] = 0xe0;
    pn[7] = 7;
    ble_br_test_util_rfcomm_rx_mcc(
        &ble_br_hfp_hf_test_chan, BLE_BR_TEST_UTIL_RFCOMM_ADDR(0, 0),
        BLE_BR_TEST_UTIL_RFCOMM_MCC(BLE_BR_TEST_UTIL_RFCOMM_MCC_PN, 0), pn,
        sizeof pn);

    ble_br_test_util_rfcomm_verify_tx(
        &ble_br_hfp_hf_test_chan,
        BLE_BR_TEST_UTIL_RFCOMM_ADDR(BLE_BR_HFP_HF_TEST_AG_DLCI, 1),
        BLE_BR_TEST_UTIL_RFCOMM_SABM | BLE_BR_TEST_UTIL_RFCOMM_PF, -1, &len);
    ble_br_test_util_verify_tx_none();
}

/**
 * Has the audio gateway accept the link the host gave up since.
 */
static void
ble_br_hfp_hf_test_util_rx_late_ua(void)
{
    ble_br_test_util_rfcomm_rx(
        &ble_br_hfp_hf_test_chan,
        BLE_BR_TEST_UTIL_RFCOMM_ADDR(BLE_BR_HFP_HF_TEST_AG_DLCI, 1),
        BLE_BR_TEST_UTIL_RFCOMM_UA | BLE_BR_TEST_UTIL_RFCOMM_PF, -1, NULL, 0);
    ble_br_test_util_tx_queue_clear();
}

TEST_CASE_SELF(ble_br_hfp_hf_test_disconnect_opening)
{
    int rc;

    ble_br_hfp_hf_test_util_init(1);
    ble_br_test_util_create_conn(3, ble_br_hfp_hf_test_addr2, 1);

    /*** We disconnect as the link to the audio gateway opens. */
    rc = ble_br_hfp_hf_connect(2);
    TEST_ASSERT_FATAL(rc == 0);
    ble_br_hfp_hf_test_util_sdp(BLE_BR_HFP_HF_TEST_AG_CHANNEL);
    ble_br_hfp_hf_test_util_rx_accept_session();
    ble_br_hfp_hf_test_util_verify_no_event();

    rc = ble_br_hfp_hf_disconnect(2);
    TEST_ASSERT(rc == 0);
    ble_br_hfp_hf_test_util_verify_connect(BLE_HS_EDONE);
    ble_br_hfp_hf_test_util_verify_no_event();
    ble_br_hfp_hf_test_util_verify_tx_close();

    rc = ble_br_hfp_hf_disconnect(2);
    TEST_ASSERT(rc == BLE_HS_ENOTCONN);

    /* The audio gateway accepts the link late: nobody waits for it. */
    ble_br_hfp_hf_test_util_rx_late_ua();
    ble_br_hfp_hf_test_util_verify_no_event();
    rc = ble_br_hfp_hf_answer(2);
    TEST_ASSERT(rc == BLE_HS_ENOTCONN);

    /* A new connection works. */
    rc = ble_br_hfp_hf_connect(2);
    TEST_ASSERT_FATAL(rc == 0);
    ble_br_hfp_hf_test_util_sdp(BLE_BR_HFP_HF_TEST_AG_CHANNEL);
    ble_br_hfp_hf_test_dlci = BLE_BR_HFP_HF_TEST_AG_DLCI;
    ble_br_hfp_hf_test_cr = 1;
    ble_br_hfp_hf_test_rx_cnt = 0;
    ble_br_test_util_rfcomm_rx_accept(&ble_br_hfp_hf_test_chan, 2,
                                      BLE_BR_HFP_HF_TEST_AG_DLCI, 7);
    ble_br_hfp_hf_test_util_rx_credits(100);
    ble_br_hfp_hf_test_util_slc(BLE_BR_HFP_HF_TEST_AG_FEAT_S4);
    ble_br_hfp_hf_test_util_disconnect();

    /*** The same, and another audio gateway connects before the first one
     * accepts the link: it is not given that link.
     */
    rc = ble_br_hfp_hf_connect(2);
    TEST_ASSERT_FATAL(rc == 0);
    ble_br_hfp_hf_test_util_sdp(BLE_BR_HFP_HF_TEST_AG_CHANNEL);
    ble_br_hfp_hf_test_util_rx_accept_session();

    rc = ble_br_hfp_hf_disconnect(2);
    TEST_ASSERT(rc == 0);
    ble_br_hfp_hf_test_util_verify_connect(BLE_HS_EDONE);
    ble_br_hfp_hf_test_util_verify_tx_close();

    ble_br_hfp_hf_test_util_select(3);
    ble_br_hfp_hf_test_util_connect(BLE_BR_HFP_HF_TEST_AG_FEAT_S4);

    ble_br_hfp_hf_test_util_select(2);
    ble_br_hfp_hf_test_util_rx_late_ua();
    ble_br_hfp_hf_test_util_verify_no_event();
    rc = ble_br_hfp_hf_answer(2);
    TEST_ASSERT(rc == BLE_HS_ENOTCONN);

    /* The other audio gateway has its connection, on its own link. */
    ble_br_hfp_hf_test_util_select(3);
    rc = ble_br_hfp_hf_answer(3);
    TEST_ASSERT(rc == 0);
    ble_br_hfp_hf_test_util_verify_tx("ATA\r");
    ble_br_hfp_hf_test_util_rx("\r\nOK\r\n");
    ble_br_hfp_hf_test_util_verify_cmd_complete(0);
    ble_br_hfp_hf_test_util_disconnect();

    ble_br_hfp_hf_test_util_verify_no_event();
    ble_br_test_util_verify_tx_none();
    ble_hs_test_util_assert_mbufs_freed(NULL);
}

/**
 * Has the audio gateway start a session and negotiate the parameters of a
 * link to the service of the host, which it does not open yet.
 */
static void
ble_br_hfp_hf_test_util_rx_open_pn(void)
{
    uint8_t pn[8];

    ble_br_hfp_hf_test_dlci = BLE_BR_HFP_HF_TEST_DLCI;
    ble_br_hfp_hf_test_cr = 0;
    ble_br_hfp_hf_test_rx_cnt = 0;

    ble_br_test_util_rfcomm_rx_session(&ble_br_hfp_hf_test_chan,
                                       ble_br_hfp_hf_test_conn_handle);

    memset(pn, 0, sizeof pn);
    pn[0] = BLE_BR_HFP_HF_TEST_DLCI;
    pn[1] = 0xf0;
    put_le16(pn + 4, MYNEWT_VAL(BLE_BREDR_RFCOMM_MTU));
    pn[7] = 7;
    ble_br_test_util_rfcomm_rx_mcc(
        &ble_br_hfp_hf_test_chan, BLE_BR_TEST_UTIL_RFCOMM_ADDR(0, 1),
        BLE_BR_TEST_UTIL_RFCOMM_MCC(BLE_BR_TEST_UTIL_RFCOMM_MCC_PN, 1), pn,
        sizeof pn);

    pn[1] = 0xe0;
    pn[7] = BLE_BR_TEST_UTIL_RFCOMM_CREDITS;
    ble_br_test_util_rfcomm_verify_tx_mcc(
        &ble_br_hfp_hf_test_chan, BLE_BR_TEST_UTIL_RFCOMM_ADDR(0, 0),
        BLE_BR_TEST_UTIL_RFCOMM_MCC(BLE_BR_TEST_UTIL_RFCOMM_MCC_PN, 0), pn,
        sizeof pn);
    ble_br_test_util_verify_tx_none();
}

/**
 * Has the audio gateway open the link the host gave up since.
 */
static void
ble_br_hfp_hf_test_util_rx_late_sabm(void)
{
    ble_br_test_util_rfcomm_rx(
        &ble_br_hfp_hf_test_chan,
        BLE_BR_TEST_UTIL_RFCOMM_ADDR(BLE_BR_HFP_HF_TEST_DLCI, 1),
        BLE_BR_TEST_UTIL_RFCOMM_SABM | BLE_BR_TEST_UTIL_RFCOMM_PF, -1, NULL, 0);
    ble_br_test_util_tx_queue_clear();
}

TEST_CASE_SELF(ble_br_hfp_hf_test_disconnect_opening_incoming)
{
    int rc;

    ble_br_hfp_hf_test_util_init(1);
    ble_br_test_util_create_conn(3, ble_br_hfp_hf_test_addr2, 1);

    /*** We disconnect as the audio gateway opens its link. */
    ble_br_hfp_hf_test_util_rx_open_pn();
    ble_br_hfp_hf_test_util_verify_no_event();

    rc = ble_br_hfp_hf_connect(2);
    TEST_ASSERT(rc == BLE_HS_EALREADY);

    rc = ble_br_hfp_hf_disconnect(2);
    TEST_ASSERT(rc == 0);
    ble_br_hfp_hf_test_util_verify_connect(BLE_HS_EDONE);
    ble_br_hfp_hf_test_util_verify_no_event();

    /* The session has no link left. */
    ble_br_test_util_l2cap_verify_tx_disconnect(&ble_br_hfp_hf_test_chan);
    ble_br_test_util_verify_tx_none();

    rc = ble_br_hfp_hf_disconnect(2);
    TEST_ASSERT(rc == BLE_HS_ENOTCONN);

    ble_br_hfp_hf_test_util_rx_late_sabm();
    ble_br_hfp_hf_test_util_verify_no_event();
    rc = ble_br_hfp_hf_answer(2);
    TEST_ASSERT(rc == BLE_HS_ENOTCONN);

    /* A new connection works. */
    ble_br_hfp_hf_test_util_connect(BLE_BR_HFP_HF_TEST_AG_FEAT_S4);
    ble_br_hfp_hf_test_util_disconnect();

    /*** The same, and another audio gateway connects before the first one
     * opens the link: it is not given that link.
     */
    ble_br_hfp_hf_test_util_rx_open_pn();

    rc = ble_br_hfp_hf_disconnect(2);
    TEST_ASSERT(rc == 0);
    ble_br_hfp_hf_test_util_verify_connect(BLE_HS_EDONE);
    ble_br_test_util_l2cap_verify_tx_disconnect(&ble_br_hfp_hf_test_chan);

    ble_br_hfp_hf_test_util_select(3);
    ble_br_hfp_hf_test_util_connect(BLE_BR_HFP_HF_TEST_AG_FEAT_S4);

    ble_br_hfp_hf_test_util_select(2);
    ble_br_hfp_hf_test_util_rx_late_sabm();
    ble_br_hfp_hf_test_util_verify_no_event();
    rc = ble_br_hfp_hf_answer(2);
    TEST_ASSERT(rc == BLE_HS_ENOTCONN);

    ble_br_hfp_hf_test_util_select(3);
    rc = ble_br_hfp_hf_answer(3);
    TEST_ASSERT(rc == 0);
    ble_br_hfp_hf_test_util_verify_tx("ATA\r");
    ble_br_hfp_hf_test_util_rx("\r\nOK\r\n");
    ble_br_hfp_hf_test_util_verify_cmd_complete(0);
    ble_br_hfp_hf_test_util_disconnect();

    ble_br_hfp_hf_test_util_verify_no_event();
    ble_br_test_util_verify_tx_none();
    ble_hs_test_util_assert_mbufs_freed(NULL);
}

/**
 * The application asks for all it can as it is told the audio ended.
 */
static void
ble_br_hfp_hf_test_hook_audio_disconnect(const struct ble_br_hfp_hf_event *event)
{
    if (event->type != BLE_BR_HFP_HF_EVENT_AUDIO_DISCONNECT) {
        return;
    }

    ble_br_hfp_hf_test_hook_cnt++;
    ble_br_hfp_hf_test_hook_rcs[0] = ble_br_hfp_hf_audio_connect(event->conn_handle);
    ble_br_hfp_hf_test_hook_rcs[1] = ble_br_hfp_hf_set_volume(event->conn_handle, 5);
    ble_br_hfp_hf_test_hook_rcs[2] = ble_br_hfp_hf_hangup(event->conn_handle);
    ble_br_hfp_hf_test_hook_rcs[3] = ble_br_hfp_hf_disconnect(event->conn_handle);
}

TEST_CASE_SELF(ble_br_hfp_hf_test_close_reentrant)
{
    const struct ble_br_hfp_hf_event *event;
    int rc;

    ble_br_hfp_hf_test_util_init(1);
    ble_br_hfp_hf_test_util_connect(BLE_BR_HFP_HF_TEST_AG_FEAT_S4);
    ble_br_hfp_hf_test_util_rx_audio(BLE_HCI_LINK_TYPE_ESCO,
                                     &ble_br_hfp_hf_test_params_esco);

    /*** The audio gateway closes the link while audio is up, and the
     * application calls back in as it is told the audio ended.
     */
    ble_br_hfp_hf_test_cb_hook = ble_br_hfp_hf_test_hook_audio_disconnect;

    ble_hs_test_util_hci_ack_set_disconnect(0);
    ble_br_test_util_rfcomm_rx(
        &ble_br_hfp_hf_test_chan,
        BLE_BR_TEST_UTIL_RFCOMM_ADDR(ble_br_hfp_hf_test_dlci, 1),
        BLE_BR_TEST_UTIL_RFCOMM_DISC | BLE_BR_TEST_UTIL_RFCOMM_PF, -1, NULL, 0);
    ble_br_test_util_tx_queue_clear();

    ble_hs_test_util_hci_verify_tx_disconnect(BLE_BR_HFP_HF_TEST_SCO_HANDLE,
                                              BLE_ERR_REM_USER_CONN_TERM);
    TEST_ASSERT(ble_hs_test_util_hci_out_first() == NULL);

    /* The connection is over for all of it but the gain, which is kept. */
    TEST_ASSERT(ble_br_hfp_hf_test_hook_cnt == 1);
    TEST_ASSERT(ble_br_hfp_hf_test_hook_rcs[0] == BLE_HS_ENOTCONN);
    TEST_ASSERT(ble_br_hfp_hf_test_hook_rcs[1] == 0);
    TEST_ASSERT(ble_br_hfp_hf_test_hook_rcs[2] == BLE_HS_ENOTCONN);
    TEST_ASSERT(ble_br_hfp_hf_test_hook_rcs[3] == BLE_HS_ENOTCONN);

    event = ble_br_hfp_hf_test_util_event_next();
    TEST_ASSERT(event->type == BLE_BR_HFP_HF_EVENT_AUDIO_DISCONNECT);
    TEST_ASSERT(event->audio_disconnect.sco_handle == BLE_BR_HFP_HF_TEST_SCO_HANDLE);
    ble_br_hfp_hf_test_util_verify_event(BLE_BR_HFP_HF_EVENT_DISCONNECT);
    ble_br_hfp_hf_test_util_verify_no_event();

    ble_br_hfp_hf_test_cb_hook = NULL;

    ble_hs_test_util_hci_rx_disconn_complete_event(BLE_BR_HFP_HF_TEST_SCO_HANDLE,
                                                   0, BLE_ERR_CONN_TERM_LOCAL);
    ble_br_hfp_hf_test_util_verify_no_event();

    rc = ble_br_hfp_hf_disconnect(2);
    TEST_ASSERT(rc == BLE_HS_ENOTCONN);

    /*** The audio gateway is back, and is told the gain that was kept. */
    ble_hs_test_util_hci_rx_disconn_complete_event(2, 0, BLE_ERR_CONN_SPVN_TMO);
    ble_br_test_util_tx_queue_clear();
    ble_br_test_util_gap_event_next();
    ble_br_hfp_hf_test_util_verify_no_event();
    ble_br_test_util_create_conn(2, ble_br_hfp_hf_test_addr, 1);

    ble_br_hfp_hf_test_spk_gain = 5;
    ble_br_hfp_hf_test_util_connect(BLE_BR_HFP_HF_TEST_AG_FEAT_S4);
    ble_br_hfp_hf_test_util_rx_audio(BLE_HCI_LINK_TYPE_ESCO,
                                     &ble_br_hfp_hf_test_params_esco);
    ble_br_hfp_hf_test_util_rx_audio_disconnect();
    ble_br_hfp_hf_test_util_disconnect();

    ble_br_test_util_verify_tx_none();
    ble_hs_test_util_assert_mbufs_freed(NULL);
}

TEST_CASE_SELF(ble_br_hfp_hf_test_call_cmds)
{
    static const char digits[] = "0123456789*#ABCD";
    char at[BLE_BR_HFP_HF_AT_MAX_LEN + 2];
    char cmd[BLE_BR_HFP_HF_AT_MAX_LEN + 3];
    int rc;
    int i;

    ble_br_hfp_hf_test_util_init(1);

    /*** No connection yet. */
    rc = ble_br_hfp_hf_redial(2);
    TEST_ASSERT(rc == BLE_HS_ENOTCONN);
    rc = ble_br_hfp_hf_send_dtmf(2, '1');
    TEST_ASSERT(rc == BLE_HS_ENOTCONN);
    rc = ble_br_hfp_hf_send_at(2, "AT+CNUM");
    TEST_ASSERT(rc == BLE_HS_ENOTCONN);

    ble_br_hfp_hf_test_util_connect(BLE_BR_HFP_HF_TEST_AG_FEAT_S4);

    /*** The results tell which command they are of. */
    rc = ble_br_hfp_hf_answer(2);
    TEST_ASSERT(rc == 0);
    ble_br_hfp_hf_test_util_verify_tx("ATA\r");
    rc = ble_br_hfp_hf_hangup(2);
    TEST_ASSERT(rc == 0);
    rc = ble_br_hfp_hf_dial(2, "5551234");
    TEST_ASSERT(rc == 0);

    ble_br_hfp_hf_test_util_rx("\r\nOK\r\n");
    ble_br_hfp_hf_test_util_verify_cmd(BLE_BR_HFP_HF_CMD_ANSWER, 0);
    ble_br_hfp_hf_test_util_verify_tx("AT+CHUP\r");
    ble_br_hfp_hf_test_util_rx("\r\nERROR\r\n");
    ble_br_hfp_hf_test_util_verify_cmd(BLE_BR_HFP_HF_CMD_HANGUP, BLE_HS_EREJECT);
    ble_br_hfp_hf_test_util_verify_tx("ATD5551234;\r");
    ble_br_hfp_hf_test_util_rx("\r\nOK\r\n");
    ble_br_hfp_hf_test_util_verify_cmd(BLE_BR_HFP_HF_CMD_DIAL, 0);

    /*** The last number is called again. */
    rc = ble_br_hfp_hf_redial(2);
    TEST_ASSERT(rc == 0);
    ble_br_hfp_hf_test_util_verify_tx("AT+BLDN\r");
    ble_br_hfp_hf_test_util_verify_no_event();
    ble_br_hfp_hf_test_util_rx("\r\nOK\r\n");
    ble_br_hfp_hf_test_util_verify_cmd(BLE_BR_HFP_HF_CMD_REDIAL, 0);

    /* The audio gateway has none. */
    rc = ble_br_hfp_hf_redial(2);
    TEST_ASSERT(rc == 0);
    ble_br_hfp_hf_test_util_verify_tx("AT+BLDN\r");
    ble_br_hfp_hf_test_util_rx("\r\nERROR\r\n");
    ble_br_hfp_hf_test_util_verify_cmd(BLE_BR_HFP_HF_CMD_REDIAL, BLE_HS_EREJECT);

    /*** Each of the DTMF tones. */
    for (i = 0; digits[i] != '\0'; i++) {
        rc = ble_br_hfp_hf_send_dtmf(2, digits[i]);
        TEST_ASSERT(rc == 0);
        snprintf(cmd, sizeof cmd, "AT+VTS=%c\r", digits[i]);
        ble_br_hfp_hf_test_util_verify_tx(cmd);
        ble_br_hfp_hf_test_util_rx("\r\nOK\r\n");
        ble_br_hfp_hf_test_util_verify_cmd(BLE_BR_HFP_HF_CMD_DTMF, 0);
    }

    /* What is no tone. */
    rc = ble_br_hfp_hf_send_dtmf(2, 'E');
    TEST_ASSERT(rc == BLE_HS_EINVAL);
    rc = ble_br_hfp_hf_send_dtmf(2, 'a');
    TEST_ASSERT(rc == BLE_HS_EINVAL);
    rc = ble_br_hfp_hf_send_dtmf(2, '+');
    TEST_ASSERT(rc == BLE_HS_EINVAL);
    rc = ble_br_hfp_hf_send_dtmf(2, '\r');
    TEST_ASSERT(rc == BLE_HS_EINVAL);
    rc = ble_br_hfp_hf_send_dtmf(2, '\0');
    TEST_ASSERT(rc == BLE_HS_EINVAL);
    ble_br_test_util_verify_tx_none();

    /*** A command the host has no function for. */
    rc = ble_br_hfp_hf_send_at(2, "AT+CNUM");
    TEST_ASSERT(rc == 0);
    ble_br_hfp_hf_test_util_verify_tx("AT+CNUM\r");
    ble_br_hfp_hf_test_util_rx("\r\n+CNUM: ,\"5551234\",129,,4\r\n");
    ble_br_hfp_hf_test_util_verify_no_event();
    ble_br_hfp_hf_test_util_rx("\r\nOK\r\n");
    ble_br_hfp_hf_test_util_verify_cmd(BLE_BR_HFP_HF_CMD_AT, 0);

    /* The longest one. */
    memset(at, 'x', sizeof at);
    memcpy(at, "AT+", 3);
    at[BLE_BR_HFP_HF_AT_MAX_LEN] = '\0';
    rc = ble_br_hfp_hf_send_at(2, at);
    TEST_ASSERT(rc == 0);
    snprintf(cmd, sizeof cmd, "%s\r", at);
    ble_br_hfp_hf_test_util_verify_tx(cmd);
    ble_br_hfp_hf_test_util_rx("\r\nERROR\r\n");
    ble_br_hfp_hf_test_util_verify_cmd(BLE_BR_HFP_HF_CMD_AT, BLE_HS_EREJECT);

    /* One that is too long, and ones that are not a command. */
    at[BLE_BR_HFP_HF_AT_MAX_LEN] = 'x';
    at[BLE_BR_HFP_HF_AT_MAX_LEN + 1] = '\0';
    rc = ble_br_hfp_hf_send_at(2, at);
    TEST_ASSERT(rc == BLE_HS_EINVAL);
    rc = ble_br_hfp_hf_send_at(2, "");
    TEST_ASSERT(rc == BLE_HS_EINVAL);
    rc = ble_br_hfp_hf_send_at(2, "AT");
    TEST_ASSERT(rc == BLE_HS_EINVAL);
    rc = ble_br_hfp_hf_send_at(2, "+CNUM");
    TEST_ASSERT(rc == BLE_HS_EINVAL);
    rc = ble_br_hfp_hf_send_at(2, "AT+CNUM\r");
    TEST_ASSERT(rc == BLE_HS_EINVAL);
    rc = ble_br_hfp_hf_send_at(2, "AT+CHUP\rATA");
    TEST_ASSERT(rc == BLE_HS_EINVAL);
    rc = ble_br_hfp_hf_send_at(2, "AT+CHUP\nATA");
    TEST_ASSERT(rc == BLE_HS_EINVAL);
    rc = ble_br_hfp_hf_send_at(2, "AT+\x01");
    TEST_ASSERT(rc == BLE_HS_EINVAL);
    rc = ble_br_hfp_hf_send_at(2, "AT+\xc3\xa9");
    TEST_ASSERT(rc == BLE_HS_EINVAL);

    ble_br_hfp_hf_test_util_verify_no_event();
    ble_br_test_util_verify_tx_none();
    ble_hs_test_util_assert_mbufs_freed(NULL);
}

TEST_CASE_SELF(ble_br_hfp_hf_test_lines)
{
    char line[120];
    int rc;

    ble_br_hfp_hf_test_util_init(1);
    ble_br_hfp_hf_test_util_connect(BLE_BR_HFP_HF_TEST_AG_FEAT_S4);

    /*** Results with spaces around them. */
    rc = ble_br_hfp_hf_answer(2);
    TEST_ASSERT(rc == 0);
    ble_br_hfp_hf_test_util_verify_tx("ATA\r");
    ble_br_hfp_hf_test_util_rx("\r\n OK \r\n");
    ble_br_hfp_hf_test_util_verify_cmd_complete(0);

    rc = ble_br_hfp_hf_answer(2);
    TEST_ASSERT(rc == 0);
    ble_br_hfp_hf_test_util_verify_tx("ATA\r");
    ble_br_hfp_hf_test_util_rx("\r\nERROR  \r\n");
    ble_br_hfp_hf_test_util_verify_cmd_complete(BLE_HS_EREJECT);

    ble_br_hfp_hf_test_util_rx("\r\n  RING\r\n");
    ble_br_hfp_hf_test_util_verify_event(BLE_BR_HFP_HF_EVENT_RING);

    ble_br_hfp_hf_test_util_rx("\r\n +CIEV: 2,1 \r\n");
    ble_br_hfp_hf_test_util_verify_indicator(BLE_BR_HFP_HF_IND_CALL, 1);

    /* A line of spaces is none. */
    ble_br_hfp_hf_test_util_rx("\r\n   \r\n");
    ble_br_hfp_hf_test_util_verify_no_event();

    /*** A line longer than the host keeps is dropped, not cut. */
    ble_br_hfp_hf_test_util_rx("\r\n+CIEV: 2,0");
    memset(line, ' ', sizeof line - 1);
    line[sizeof line - 1] = '\0';
    ble_br_hfp_hf_test_util_rx(line);
    ble_br_hfp_hf_test_util_rx(line);
    ble_br_hfp_hf_test_util_rx(line);
    ble_br_hfp_hf_test_util_rx("\r\n");
    ble_br_hfp_hf_test_util_verify_no_event();

    rc = ble_br_hfp_hf_answer(2);
    TEST_ASSERT(rc == 0);
    ble_br_hfp_hf_test_util_verify_tx("ATA\r");
    ble_br_hfp_hf_test_util_rx("\r\nOK");
    ble_br_hfp_hf_test_util_rx(line);
    ble_br_hfp_hf_test_util_rx(line);
    ble_br_hfp_hf_test_util_rx(line);
    ble_br_hfp_hf_test_util_rx("x\r\n");
    ble_br_hfp_hf_test_util_verify_no_event();

    /* The line after it is taken. */
    ble_br_hfp_hf_test_util_rx("\r\nOK\r\n");
    ble_br_hfp_hf_test_util_verify_cmd_complete(0);

    ble_br_hfp_hf_test_util_verify_no_event();
    ble_br_test_util_verify_tx_none();
    ble_hs_test_util_assert_mbufs_freed(NULL);
}

TEST_CASE_SELF(ble_br_hfp_hf_test_brsf_late)
{
    int rc;

    ble_br_hfp_hf_test_util_init(1);
    ble_br_hfp_hf_test_util_rx_open();

    /*** The audio gateway gives its features again, with others, past the
     * step of the setup they are for: they are not taken.
     */
    ble_br_hfp_hf_test_util_verify_tx_brsf();
    ble_br_hfp_hf_test_util_rx("\r\n+BRSF: " BLE_BR_HFP_HF_TEST_AG_FEAT_S4 "\r\n");
    ble_br_hfp_hf_test_util_rx("\r\nOK\r\n");

    ble_br_hfp_hf_test_util_verify_tx("AT+CIND=?\r");
    ble_br_hfp_hf_test_util_rx("\r\n+BRSF: " BLE_BR_HFP_HF_TEST_AG_FEAT_CODEC "\r\n");
    ble_br_hfp_hf_test_util_rx(ble_br_hfp_hf_test_cind1);
    ble_br_hfp_hf_test_util_rx(ble_br_hfp_hf_test_cind2);
    ble_br_hfp_hf_test_util_rx("\r\nOK\r\n");

    ble_br_hfp_hf_test_util_verify_tx("AT+CIND?\r");
    ble_br_hfp_hf_test_util_rx("\r\n+BRSF: " BLE_BR_HFP_HF_TEST_AG_FEAT_INBAND "\r\n");
    ble_br_hfp_hf_test_util_rx("\r\nOK\r\n");

    ble_br_hfp_hf_test_util_verify_tx("AT+CMER=3,0,0,1\r");
    ble_br_hfp_hf_test_util_rx("\r\nOK\r\n");

    /* No in-band ring tone. */
    ble_br_hfp_hf_test_util_slc_done(atoi(BLE_BR_HFP_HF_TEST_AG_FEAT_S4));

    ble_br_hfp_hf_test_util_rx("\r\n+BRSF: " BLE_BR_HFP_HF_TEST_AG_FEAT_CODEC "\r\n");

    /* No codec negotiation: the host sets the audio connection up. */
    ble_br_test_util_ack_set(BLE_HCI_OCF_SETUP_SYNCH_CONN, 0);
    rc = ble_br_hfp_hf_audio_connect(2);
    TEST_ASSERT(rc == 0);
    ble_br_hfp_hf_test_util_verify_tx_setup(BLE_BR_HFP_HF_TEST_S4);
    ble_br_test_util_verify_tx_none();

    ble_br_hfp_hf_test_util_verify_no_event();
    ble_hs_test_util_assert_mbufs_freed(NULL);
}

/**
 * Has the controller tell a synchronous connection is up, with the coding
 * on air and the packet lengths specified.
 */
static void
ble_br_hfp_hf_test_util_rx_synch_conn_cmp(uint8_t air_mode, uint16_t rx_len,
                                          uint16_t tx_len)
{
    struct ble_hci_ev_synch_conn_comp ev;

    memset(&ev, 0, sizeof ev);
    ev.conn_handle = htole16(BLE_BR_HFP_HF_TEST_SCO_HANDLE);
    memcpy(ev.bd_addr, ble_br_hfp_hf_test_peer_addr, BLE_DEV_ADDR_LEN);
    ev.link_type = BLE_HCI_LINK_TYPE_ESCO;
    ev.tx_interval = 12;
    ev.retrans_window = 2;
    ev.rx_pkt_len = htole16(rx_len);
    ev.tx_pkt_len = htole16(tx_len);
    ev.air_mode = air_mode;

    ble_br_test_util_rx_evt(BLE_HCI_EVCODE_SYNCH_CONN_COMP, &ev, sizeof ev);
}

/**
 * Has the controller tell a synchronous connection changed.
 */
static void
ble_br_hfp_hf_test_util_rx_synch_conn_chg(uint8_t status, uint16_t sco_handle,
                                          uint16_t rx_len, uint16_t tx_len)
{
    struct ble_hci_ev_synch_conn_chg ev;

    memset(&ev, 0, sizeof ev);
    ev.status = status;
    ev.conn_handle = htole16(sco_handle);
    ev.tx_interval = 6;
    ev.retrans_window = 2;
    ev.rx_pkt_len = htole16(rx_len);
    ev.tx_pkt_len = htole16(tx_len);

    ble_br_test_util_rx_evt(BLE_HCI_EVCODE_SYNCH_CONN_CHG, &ev, sizeof ev);
}

TEST_CASE_SELF(ble_br_hfp_hf_test_audio_params)
{
    const struct ble_br_hfp_hf_event *event;

    ble_br_hfp_hf_test_util_init(1);
    ble_br_hfp_hf_test_util_connect(BLE_BR_HFP_HF_TEST_AG_FEAT_S4);

    /*** The application is told what the controllers agreed to. */
    ble_br_test_util_ack_set(BLE_HCI_OCF_ACCEPT_SYNCH_CONN_REQ, 0);
    ble_br_test_util_rx_conn_request(ble_br_hfp_hf_test_addr, BLE_HCI_LINK_TYPE_ESCO);
    ble_br_test_util_verify_tx_accept_synch_conn(ble_br_hfp_hf_test_addr,
                                                 &ble_br_hfp_hf_test_params_esco);
    ble_br_hfp_hf_test_util_rx_synch_conn_cmp(BLE_BR_HFP_HF_AIR_MODE_CVSD, 60, 30);

    event = ble_br_hfp_hf_test_util_event_next();
    TEST_ASSERT(event->type == BLE_BR_HFP_HF_EVENT_AUDIO_CONNECT);
    TEST_ASSERT(event->audio_connect.status == 0);
    TEST_ASSERT(event->audio_connect.sco_handle == BLE_BR_HFP_HF_TEST_SCO_HANDLE);
    TEST_ASSERT(event->audio_connect.codec == BLE_BR_HFP_HF_CODEC_CVSD);
    TEST_ASSERT(event->audio_connect.air_mode == BLE_BR_HFP_HF_AIR_MODE_CVSD);
    TEST_ASSERT(event->audio_connect.rx_pkt_len == 60);
    TEST_ASSERT(event->audio_connect.tx_pkt_len == 30);

    /*** The controllers change the packets. */
    ble_br_hfp_hf_test_util_rx_synch_conn_chg(0, BLE_BR_HFP_HF_TEST_SCO_HANDLE,
                                              120, 90);

    event = ble_br_hfp_hf_test_util_event_next();
    TEST_ASSERT(event->type == BLE_BR_HFP_HF_EVENT_AUDIO_CHANGE);
    TEST_ASSERT(event->audio_change.sco_handle == BLE_BR_HFP_HF_TEST_SCO_HANDLE);
    TEST_ASSERT(event->audio_change.rx_pkt_len == 120);
    TEST_ASSERT(event->audio_change.tx_pkt_len == 90);

    /* A change that failed, and one of another connection. */
    ble_br_hfp_hf_test_util_rx_synch_conn_chg(BLE_ERR_UNSUPPORTED,
                                              BLE_BR_HFP_HF_TEST_SCO_HANDLE, 30, 30);
    ble_br_hfp_hf_test_util_rx_synch_conn_chg(0, BLE_BR_HFP_HF_TEST_SCO_HANDLE + 1,
                                              30, 30);
    ble_br_hfp_hf_test_util_verify_no_event();

    ble_br_hfp_hf_test_util_rx_audio_disconnect();

    /* Nor of one that is over. */
    ble_br_hfp_hf_test_util_rx_synch_conn_chg(0, BLE_BR_HFP_HF_TEST_SCO_HANDLE,
                                              30, 30);
    ble_br_hfp_hf_test_util_verify_no_event();

    /*** Transparent data. */
    ble_br_test_util_ack_set(BLE_HCI_OCF_ACCEPT_SYNCH_CONN_REQ, 0);
    ble_br_test_util_rx_conn_request(ble_br_hfp_hf_test_addr, BLE_HCI_LINK_TYPE_ESCO);
    ble_br_test_util_verify_tx_accept_synch_conn(ble_br_hfp_hf_test_addr,
                                                 &ble_br_hfp_hf_test_params_esco);
    ble_br_hfp_hf_test_util_rx_synch_conn_cmp(BLE_BR_HFP_HF_AIR_MODE_TRANSPARENT,
                                              60, 60);

    event = ble_br_hfp_hf_test_util_event_next();
    TEST_ASSERT(event->type == BLE_BR_HFP_HF_EVENT_AUDIO_CONNECT);
    TEST_ASSERT(event->audio_connect.air_mode == BLE_BR_HFP_HF_AIR_MODE_TRANSPARENT);
    TEST_ASSERT(event->audio_connect.rx_pkt_len == 60);
    TEST_ASSERT(event->audio_connect.tx_pkt_len == 60);

    ble_br_hfp_hf_test_util_rx_audio_disconnect();

    ble_br_hfp_hf_test_util_verify_no_event();
    ble_br_test_util_verify_tx_none();
    ble_hs_test_util_assert_mbufs_freed(NULL);
}

TEST_CASE_SELF(ble_br_hfp_hf_test_audio_release)
{
    const struct ble_br_hfp_hf_event *event;
    int32_t ticks_from_now;
    int32_t retry_ticks;
    uint8_t param_len;
    uint8_t *param;
    int rc;

    ble_br_hfp_hf_test_util_init(1);

    retry_ticks = ble_npl_time_ms_to_ticks32(1000);

    /*** The service level connection ends while audio is up, and the
     * controller refuses to end the audio connection: it is asked again
     * until it does.
     */
    ble_br_hfp_hf_test_util_connect(BLE_BR_HFP_HF_TEST_AG_FEAT_S4);
    ble_br_hfp_hf_test_util_rx_audio(BLE_HCI_LINK_TYPE_ESCO,
                                     &ble_br_hfp_hf_test_params_esco);

    ble_hs_test_util_hci_ack_set_disconnect(BLE_ERR_CMD_DISALLOWED);
    rc = ble_br_hfp_hf_disconnect(2);
    TEST_ASSERT(rc == 0);
    ble_hs_test_util_hci_verify_tx_disconnect(BLE_BR_HFP_HF_TEST_SCO_HANDLE,
                                              BLE_ERR_REM_USER_CONN_TERM);

    /* The application is told all the same. */
    event = ble_br_hfp_hf_test_util_event_next();
    TEST_ASSERT(event->type == BLE_BR_HFP_HF_EVENT_AUDIO_DISCONNECT);
    ble_br_hfp_hf_test_util_verify_event(BLE_BR_HFP_HF_EVENT_DISCONNECT);
    ble_br_hfp_hf_test_util_verify_no_event();
    ble_br_hfp_hf_test_util_verify_tx_close();

    ticks_from_now = ble_br_test_util_time_advance(0);
    TEST_ASSERT(ticks_from_now == retry_ticks);

    ticks_from_now = ble_br_test_util_time_advance(retry_ticks - 1);
    TEST_ASSERT(ticks_from_now == 1);
    TEST_ASSERT(ble_hs_test_util_hci_out_first() == NULL);

    /* Refused again. */
    ble_hs_test_util_hci_ack_set_disconnect(BLE_ERR_CMD_DISALLOWED);
    ticks_from_now = ble_br_test_util_time_advance(1);
    TEST_ASSERT(ticks_from_now == retry_ticks);
    ble_hs_test_util_hci_verify_tx_disconnect(BLE_BR_HFP_HF_TEST_SCO_HANDLE,
                                              BLE_ERR_REM_USER_CONN_TERM);

    /* The audio gateway is back meanwhile: no audio yet. */
    ble_br_hfp_hf_test_util_connect(BLE_BR_HFP_HF_TEST_AG_FEAT_S4);

    ble_br_test_util_ack_set(BLE_HCI_OCF_REJECT_SYNCH_CONN_REQ, 0);
    ble_br_test_util_rx_conn_request(ble_br_hfp_hf_test_addr, BLE_HCI_LINK_TYPE_ESCO);
    param = ble_hs_test_util_hci_verify_tx(
        BLE_HCI_OGF_LINK_CTRL, BLE_HCI_OCF_REJECT_SYNCH_CONN_REQ, &param_len);
    TEST_ASSERT(memcmp(param, ble_br_hfp_hf_test_addr, BLE_DEV_ADDR_LEN) == 0);

    rc = ble_br_hfp_hf_audio_disconnect(2);
    TEST_ASSERT(rc == BLE_HS_ENOTCONN);

    /* Accepted. */
    ble_hs_test_util_hci_ack_set_disconnect(0);
    ticks_from_now = ble_br_test_util_time_advance(retry_ticks);
    TEST_ASSERT(ticks_from_now == BLE_HS_FOREVER);
    ble_hs_test_util_hci_verify_tx_disconnect(BLE_BR_HFP_HF_TEST_SCO_HANDLE,
                                              BLE_ERR_REM_USER_CONN_TERM);
    TEST_ASSERT(ble_hs_test_util_hci_out_first() == NULL);

    ble_hs_test_util_hci_rx_disconn_complete_event(BLE_BR_HFP_HF_TEST_SCO_HANDLE,
                                                   0, BLE_ERR_CONN_TERM_LOCAL);
    ble_br_hfp_hf_test_util_verify_no_event();

    /* The audio can be had again. */
    ble_br_hfp_hf_test_util_rx_audio(BLE_HCI_LINK_TYPE_ESCO,
                                     &ble_br_hfp_hf_test_params_esco);

    /*** The same, and the audio gateway ends the audio connection before
     * the controller is asked again.
     */
    ble_hs_test_util_hci_ack_set_disconnect(BLE_ERR_CMD_DISALLOWED);
    rc = ble_br_hfp_hf_disconnect(2);
    TEST_ASSERT(rc == 0);
    ble_hs_test_util_hci_verify_tx_disconnect(BLE_BR_HFP_HF_TEST_SCO_HANDLE,
                                              BLE_ERR_REM_USER_CONN_TERM);
    ble_br_hfp_hf_test_util_verify_event(BLE_BR_HFP_HF_EVENT_AUDIO_DISCONNECT);
    ble_br_hfp_hf_test_util_verify_event(BLE_BR_HFP_HF_EVENT_DISCONNECT);
    ble_br_hfp_hf_test_util_verify_tx_close();

    ble_hs_test_util_hci_rx_disconn_complete_event(BLE_BR_HFP_HF_TEST_SCO_HANDLE,
                                                   0, BLE_ERR_REM_USER_CONN_TERM);
    ble_br_hfp_hf_test_util_verify_no_event();

    ticks_from_now = ble_br_test_util_time_advance(retry_ticks);
    TEST_ASSERT(ticks_from_now == BLE_HS_FOREVER);
    TEST_ASSERT(ble_hs_test_util_hci_out_first() == NULL);

    /*** The controller does not know the audio connection anymore: it is
     * gone.
     */
    ble_br_hfp_hf_test_util_connect(BLE_BR_HFP_HF_TEST_AG_FEAT_S4);
    ble_br_hfp_hf_test_util_rx_audio(BLE_HCI_LINK_TYPE_ESCO,
                                     &ble_br_hfp_hf_test_params_esco);

    ble_hs_test_util_hci_ack_set_disconnect(BLE_ERR_UNK_CONN_ID);
    rc = ble_br_hfp_hf_disconnect(2);
    TEST_ASSERT(rc == 0);
    ble_hs_test_util_hci_verify_tx_disconnect(BLE_BR_HFP_HF_TEST_SCO_HANDLE,
                                              BLE_ERR_REM_USER_CONN_TERM);
    ble_br_hfp_hf_test_util_verify_event(BLE_BR_HFP_HF_EVENT_AUDIO_DISCONNECT);
    ble_br_hfp_hf_test_util_verify_event(BLE_BR_HFP_HF_EVENT_DISCONNECT);
    ble_br_hfp_hf_test_util_verify_tx_close();

    ticks_from_now = ble_br_test_util_time_advance(0);
    TEST_ASSERT(ticks_from_now == BLE_HS_FOREVER);

    ble_br_hfp_hf_test_util_connect(BLE_BR_HFP_HF_TEST_AG_FEAT_S4);
    ble_br_hfp_hf_test_util_rx_audio(BLE_HCI_LINK_TYPE_ESCO,
                                     &ble_br_hfp_hf_test_params_esco);
    ble_br_hfp_hf_test_util_rx_audio_disconnect();

    /*** The audio the application gave back as it was set up: the
     * controller refuses to end it at first.
     */
    ble_br_hfp_hf_test_util_audio_setup(BLE_BR_HFP_HF_TEST_S4);
    rc = ble_br_hfp_hf_audio_disconnect(2);
    TEST_ASSERT(rc == 0);

    ble_hs_test_util_hci_ack_set_disconnect(BLE_ERR_CMD_DISALLOWED);
    ble_br_test_util_rx_synch_conn_cmp(0, BLE_BR_HFP_HF_TEST_SCO_HANDLE,
                                       ble_br_hfp_hf_test_addr,
                                       BLE_HCI_LINK_TYPE_ESCO);
    ble_hs_test_util_hci_verify_tx_disconnect(BLE_BR_HFP_HF_TEST_SCO_HANDLE,
                                              BLE_ERR_REM_USER_CONN_TERM);
    ble_br_hfp_hf_test_util_verify_audio_fail(BLE_HS_EDONE);

    ble_hs_test_util_hci_ack_set_disconnect(0);
    ticks_from_now = ble_br_test_util_time_advance(retry_ticks);
    TEST_ASSERT(ticks_from_now == BLE_HS_FOREVER);
    ble_hs_test_util_hci_verify_tx_disconnect(BLE_BR_HFP_HF_TEST_SCO_HANDLE,
                                              BLE_ERR_REM_USER_CONN_TERM);

    ble_hs_test_util_hci_rx_disconn_complete_event(BLE_BR_HFP_HF_TEST_SCO_HANDLE,
                                                   0, BLE_ERR_CONN_TERM_LOCAL);
    ble_br_hfp_hf_test_util_verify_no_event();

    /*** The audio that comes up after its service level connection ended:
     * the same.
     */
    ble_br_hfp_hf_test_util_audio_setup(BLE_BR_HFP_HF_TEST_S4);
    ble_br_hfp_hf_test_util_disconnect_audio_pending();

    ble_hs_test_util_hci_ack_set_disconnect(BLE_ERR_CMD_DISALLOWED);
    ble_br_test_util_rx_synch_conn_cmp(0, BLE_BR_HFP_HF_TEST_SCO_HANDLE,
                                       ble_br_hfp_hf_test_addr,
                                       BLE_HCI_LINK_TYPE_ESCO);
    ble_hs_test_util_hci_verify_tx_disconnect(BLE_BR_HFP_HF_TEST_SCO_HANDLE,
                                              BLE_ERR_REM_USER_CONN_TERM);
    ble_br_hfp_hf_test_util_verify_no_event();

    /* The connection is lost first: nothing is left to end. */
    ble_hs_test_util_hci_rx_disconn_complete_event(2, 0, BLE_ERR_CONN_SPVN_TMO);
    ble_br_test_util_tx_queue_clear();
    ble_br_hfp_hf_test_util_verify_no_event();

    ticks_from_now = ble_br_test_util_time_advance(retry_ticks);
    TEST_ASSERT(ticks_from_now == BLE_HS_FOREVER);
    TEST_ASSERT(ble_hs_test_util_hci_out_first() == NULL);

    ble_br_test_util_verify_tx_none();
    ble_hs_test_util_assert_mbufs_freed(NULL);
}

TEST_CASE_SELF(ble_br_hfp_hf_test_audio_cancel_accepted)
{
    int rc;

    ble_br_hfp_hf_test_util_init(1);
    ble_br_hfp_hf_test_util_connect(BLE_BR_HFP_HF_TEST_AG_FEAT_S4);

    /*** The application gives the audio back as the audio connection of
     * the audio gateway is set up: it is ended as it comes up.
     */
    ble_br_test_util_ack_set(BLE_HCI_OCF_ACCEPT_SYNCH_CONN_REQ, 0);
    ble_br_test_util_rx_conn_request(ble_br_hfp_hf_test_addr, BLE_HCI_LINK_TYPE_ESCO);
    ble_br_test_util_verify_tx_accept_synch_conn(ble_br_hfp_hf_test_addr,
                                                 &ble_br_hfp_hf_test_params_esco);

    rc = ble_br_hfp_hf_audio_disconnect(2);
    TEST_ASSERT(rc == 0);
    TEST_ASSERT(ble_hs_test_util_hci_out_first() == NULL);
    ble_br_hfp_hf_test_util_verify_no_event();

    ble_hs_test_util_hci_ack_set_disconnect(0);
    ble_br_test_util_rx_synch_conn_cmp(0, BLE_BR_HFP_HF_TEST_SCO_HANDLE,
                                       ble_br_hfp_hf_test_addr,
                                       BLE_HCI_LINK_TYPE_ESCO);
    ble_hs_test_util_hci_verify_tx_disconnect(BLE_BR_HFP_HF_TEST_SCO_HANDLE,
                                              BLE_ERR_REM_USER_CONN_TERM);
    ble_br_hfp_hf_test_util_verify_audio_fail(BLE_HS_EDONE);

    ble_hs_test_util_hci_rx_disconn_complete_event(BLE_BR_HFP_HF_TEST_SCO_HANDLE,
                                                   0, BLE_ERR_CONN_TERM_LOCAL);
    ble_br_hfp_hf_test_util_verify_no_event();

    /* The same, and it fails to come up. */
    ble_br_test_util_ack_set(BLE_HCI_OCF_ACCEPT_SYNCH_CONN_REQ, 0);
    ble_br_test_util_rx_conn_request(ble_br_hfp_hf_test_addr, BLE_HCI_LINK_TYPE_ESCO);
    ble_br_test_util_verify_tx_accept_synch_conn(ble_br_hfp_hf_test_addr,
                                                 &ble_br_hfp_hf_test_params_esco);

    rc = ble_br_hfp_hf_audio_disconnect(2);
    TEST_ASSERT(rc == 0);

    ble_br_hfp_hf_test_util_rx_setup_fail(BLE_ERR_CONN_ACCEPT_TMO);
    ble_br_hfp_hf_test_util_verify_audio_fail(BLE_HS_HCI_ERR(BLE_ERR_CONN_ACCEPT_TMO));
    TEST_ASSERT(ble_hs_test_util_hci_out_first() == NULL);

    /* Nothing is left to give back. */
    rc = ble_br_hfp_hf_audio_disconnect(2);
    TEST_ASSERT(rc == BLE_HS_ENOTCONN);

    /* The next audio connection is taken. */
    ble_br_hfp_hf_test_util_rx_audio(BLE_HCI_LINK_TYPE_ESCO,
                                     &ble_br_hfp_hf_test_params_esco);
    ble_br_hfp_hf_test_util_rx_audio_disconnect();

    ble_br_hfp_hf_test_util_verify_no_event();
    ble_br_test_util_verify_tx_none();
    ble_hs_test_util_assert_mbufs_freed(NULL);
}

#if MYNEWT_VAL(BLE_BREDR_HFP_HF_WBS)
TEST_CASE_SELF(ble_br_hfp_hf_test_wbs_audio_cancel)
{
    int32_t timeout_ticks;
    int rc;

    ble_br_hfp_hf_test_util_init(1);
    ble_br_hfp_hf_test_util_connect(BLE_BR_HFP_HF_TEST_AG_FEAT_CODEC);

    timeout_ticks = ble_npl_time_ms_to_ticks32(BLE_BR_HFP_HF_TEST_AUDIO_TIMEOUT_MS);

    /*** The application gives the audio back after it asked the audio
     * gateway for it: the audio connection is ended as it comes up.
     */
    ble_br_hfp_hf_test_util_audio_connect();

    rc = ble_br_hfp_hf_audio_disconnect(2);
    TEST_ASSERT(rc == 0);
    ble_br_hfp_hf_test_util_verify_no_event();
    ble_br_test_util_verify_tx_none();

    /* No other request until the result of this one. */
    rc = ble_br_hfp_hf_audio_connect(2);
    TEST_ASSERT(rc == BLE_HS_EALREADY);

    ble_br_hfp_hf_test_util_rx("\r\n+BCS: 2\r\n");
    ble_br_hfp_hf_test_util_verify_tx("AT+BCS=2\r");
    ble_br_hfp_hf_test_util_rx("\r\nOK\r\n");

    ble_br_test_util_ack_set(BLE_HCI_OCF_ACCEPT_SYNCH_CONN_REQ, 0);
    ble_br_test_util_rx_conn_request(ble_br_hfp_hf_test_addr, BLE_HCI_LINK_TYPE_ESCO);
    ble_br_test_util_verify_tx_accept_synch_conn(ble_br_hfp_hf_test_addr,
                                                 &ble_br_hfp_hf_test_params_msbc);

    ble_hs_test_util_hci_ack_set_disconnect(0);
    ble_br_test_util_rx_synch_conn_cmp(0, BLE_BR_HFP_HF_TEST_SCO_HANDLE,
                                       ble_br_hfp_hf_test_addr,
                                       BLE_HCI_LINK_TYPE_ESCO);
    ble_hs_test_util_hci_verify_tx_disconnect(BLE_BR_HFP_HF_TEST_SCO_HANDLE,
                                              BLE_ERR_REM_USER_CONN_TERM);
    ble_br_hfp_hf_test_util_verify_audio_fail(BLE_HS_EDONE);

    ble_hs_test_util_hci_rx_disconn_complete_event(BLE_BR_HFP_HF_TEST_SCO_HANDLE,
                                                   0, BLE_ERR_CONN_TERM_LOCAL);
    ble_br_hfp_hf_test_util_verify_no_event();

    TEST_ASSERT(ble_br_test_util_time_advance(0) == BLE_HS_FOREVER);

    /*** The same before the audio gateway answers, which it does with a
     * refusal: nothing is left to give back.
     */
    rc = ble_br_hfp_hf_audio_connect(2);
    TEST_ASSERT(rc == 0);
    ble_br_hfp_hf_test_util_verify_tx("AT+BCC\r");

    rc = ble_br_hfp_hf_audio_disconnect(2);
    TEST_ASSERT(rc == 0);

    ble_br_hfp_hf_test_util_rx("\r\nERROR\r\n");
    ble_br_hfp_hf_test_util_verify_audio_fail(BLE_HS_EREJECT);
    ble_br_hfp_hf_test_util_verify_no_event();

    rc = ble_br_hfp_hf_audio_disconnect(2);
    TEST_ASSERT(rc == BLE_HS_ENOTCONN);

    /* The audio the audio gateway sets up later is taken. */
    ble_br_hfp_hf_test_util_rx_audio(BLE_HCI_LINK_TYPE_ESCO,
                                     &ble_br_hfp_hf_test_params_msbc);
    ble_br_hfp_hf_test_util_rx_audio_disconnect();

    /*** The same, and the audio gateway does not set the audio up. */
    ble_br_hfp_hf_test_util_audio_connect();

    rc = ble_br_hfp_hf_audio_disconnect(2);
    TEST_ASSERT(rc == 0);

    TEST_ASSERT(ble_br_test_util_time_advance(timeout_ticks) == BLE_HS_FOREVER);
    ble_br_hfp_hf_test_util_verify_audio_fail(BLE_HS_ETIMEOUT);
    ble_br_hfp_hf_test_util_verify_no_event();

    ble_br_hfp_hf_test_util_rx_audio(BLE_HCI_LINK_TYPE_ESCO,
                                     &ble_br_hfp_hf_test_params_msbc);
    ble_br_hfp_hf_test_util_rx_audio_disconnect();

    ble_br_hfp_hf_test_util_verify_no_event();
    ble_br_test_util_verify_tx_none();
    ble_hs_test_util_assert_mbufs_freed(NULL);
}

TEST_CASE_SELF(ble_br_hfp_hf_test_wbs_no_msbc)
{
    /*** A controller without transparent synchronous data: CVSD only. */
    ble_br_hfp_hf_test_util_init_features(1, ble_br_hfp_hf_test_features_no_transp);
    ble_br_hfp_hf_test_util_rx_open();

    ble_br_hfp_hf_test_util_verify_tx_brsf();
    ble_br_hfp_hf_test_util_rx("\r\n+BRSF: " BLE_BR_HFP_HF_TEST_AG_FEAT_CODEC "\r\n");
    ble_br_hfp_hf_test_util_rx("\r\nOK\r\n");

    ble_br_hfp_hf_test_util_verify_tx("AT+BAC=1\r");
    ble_br_hfp_hf_test_util_rx("\r\nOK\r\n");

    ble_br_hfp_hf_test_util_slc_indicators();
    ble_br_hfp_hf_test_util_slc_done(atoi(BLE_BR_HFP_HF_TEST_AG_FEAT_CODEC));

    /* The audio gateway selects mSBC all the same: it is told the codecs
     * again.
     */
    ble_br_hfp_hf_test_util_rx("\r\n+BCS: 2\r\n");
    ble_br_hfp_hf_test_util_verify_tx("AT+BAC=1\r");
    ble_br_hfp_hf_test_util_rx("\r\nOK\r\n");

    ble_br_hfp_hf_test_util_rx("\r\n+BCS: 1\r\n");
    ble_br_hfp_hf_test_util_verify_tx("AT+BCS=1\r");
    ble_br_hfp_hf_test_util_rx("\r\nOK\r\n");

    ble_br_hfp_hf_test_util_rx_audio(BLE_HCI_LINK_TYPE_ESCO,
                                     &ble_br_hfp_hf_test_params_esco);
    ble_br_hfp_hf_test_util_rx_audio_disconnect();

    ble_br_hfp_hf_test_util_verify_no_event();
    ble_br_test_util_verify_tx_none();

    /*** A controller without eSCO links: the same. */
    ble_br_hfp_hf_test_util_init_features(1, ble_br_hfp_hf_test_features_no_esco);
    ble_br_hfp_hf_test_util_rx_open();

    ble_br_hfp_hf_test_util_verify_tx_brsf();
    ble_br_hfp_hf_test_util_rx("\r\n+BRSF: " BLE_BR_HFP_HF_TEST_AG_FEAT_CODEC "\r\n");
    ble_br_hfp_hf_test_util_rx("\r\nOK\r\n");

    ble_br_hfp_hf_test_util_verify_tx("AT+BAC=1\r");
    ble_br_hfp_hf_test_util_rx("\r\nOK\r\n");

    ble_br_hfp_hf_test_util_slc_indicators();
    ble_br_hfp_hf_test_util_slc_done(atoi(BLE_BR_HFP_HF_TEST_AG_FEAT_CODEC));

    ble_br_hfp_hf_test_util_verify_no_event();
    ble_br_test_util_verify_tx_none();
    ble_hs_test_util_assert_mbufs_freed(NULL);
}
#endif

#endif

TEST_SUITE(ble_br_hfp_hf_test_suite)
{
#if MYNEWT_VAL(BLE_BREDR_HFP_HF)
    ble_br_hfp_hf_test_slc();
    ble_br_hfp_hf_test_slc_fail();
    ble_br_hfp_hf_test_slc_tolerant();
    ble_br_hfp_hf_test_two_ags();
    ble_br_hfp_hf_test_indicators();
    ble_br_hfp_hf_test_ring_clip();
    ble_br_hfp_hf_test_clip();
    ble_br_hfp_hf_test_cmds();
    ble_br_hfp_hf_test_call_cmds();
    ble_br_hfp_hf_test_lines();
    ble_br_hfp_hf_test_brsf_late();
    ble_br_hfp_hf_test_cmd_timeout();
    ble_br_hfp_hf_test_fragmented();
    ble_br_hfp_hf_test_disconnect();
    ble_br_hfp_hf_test_disconnect_opening();
    ble_br_hfp_hf_test_disconnect_opening_incoming();
    ble_br_hfp_hf_test_close_reentrant();
    ble_br_hfp_hf_test_outgoing();
    ble_br_hfp_hf_test_outgoing_fail();
    ble_br_hfp_hf_test_audio();
    ble_br_hfp_hf_test_audio_close();
    ble_br_hfp_hf_test_audio_no_edr();
    ble_br_hfp_hf_test_audio_fallback();
    ble_br_hfp_hf_test_audio_fallback_min();
    ble_br_hfp_hf_test_audio_abort();
    ble_br_hfp_hf_test_audio_params();
    ble_br_hfp_hf_test_audio_release();
    ble_br_hfp_hf_test_audio_cancel_accepted();
    ble_br_hfp_hf_test_gains();
    ble_br_hfp_hf_test_inband_ring();
    ble_br_hfp_hf_test_cme_error();
#if MYNEWT_VAL(BLE_BREDR_HFP_HF_WBS)
    ble_br_hfp_hf_test_wbs_slc();
    ble_br_hfp_hf_test_wbs_codec();
    ble_br_hfp_hf_test_wbs_audio_connect();
    ble_br_hfp_hf_test_wbs_audio_timeout();
    ble_br_hfp_hf_test_wbs_audio_in_time();
    ble_br_hfp_hf_test_wbs_audio_timeout_close();
    ble_br_hfp_hf_test_wbs_bac_refused();
    ble_br_hfp_hf_test_wbs_bcs_early();
    ble_br_hfp_hf_test_wbs_audio_abort();
    ble_br_hfp_hf_test_wbs_audio_cancel();
    ble_br_hfp_hf_test_wbs_no_msbc();
#endif
#if MYNEWT_VAL(BLE_BREDR_HFP_HF_ECNR)
    ble_br_hfp_hf_test_nrec();
    ble_br_hfp_hf_test_nrec_no_ag();
#else
    ble_br_hfp_hf_test_nrec_off();
#endif
#endif
}
