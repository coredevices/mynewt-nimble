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

#ifndef H_BLE_BR_HFP_HF_
#define H_BLE_BR_HFP_HF_

/**
 * @brief Bluetooth Host Hands-Free Profile, Hands-Free role
 * @defgroup bt_host_br_hfp_hf Bluetooth Host Hands-Free Profile, Hands-Free role
 * @ingroup bt_host
 *
 * Call control with an audio gateway, a phone, and the audio connection of
 * its calls. The codec of the audio is CVSD or, with wide band speech
 * (BLE_BREDR_HFP_HF_WBS), a controller that has eSCO links and transparent
 * synchronous data, and an audio gateway that selects it, mSBC. The audio
 * itself goes through the synchronous data API.
 *
 * There may be a connection with up to BLE_BREDR_HFP_HF_MAX_CONNECTIONS
 * audio gateways at a time, each told apart by its ACL connection. Only one
 * of them has the audio at a time.
 *
 * An audio gateway that refuses a command of the connection setup still
 * gets a connection, which then lacks what the command was for: there are
 * no BLE_BR_HFP_HF_EVENT_INDICATOR events with an audio gateway that
 * refuses to list its indicators or to report their changes.
 * @{
 */

#include <stdbool.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

/** Longest phone number, in characters. */
#define BLE_BR_HFP_HF_NUMBER_MAX_LEN 32

/**
 * Longest command ble_br_hfp_hf_send_at() takes, in characters, without the
 * carriage return that ends it.
 */
#define BLE_BR_HFP_HF_AT_MAX_LEN 39

/** Largest speaker gain and largest microphone gain. */
#define BLE_BR_HFP_HF_VOLUME_MAX 15

/**
 * @defgroup ble_br_hfp_hf_number_types Types of a phone number
 * @{
 */
/** The audio gateway gave no type. */
#define BLE_BR_HFP_HF_NUMBER_TYPE_NONE 0
/** A number of unknown type, the usual one of a national number. */
#define BLE_BR_HFP_HF_NUMBER_TYPE_UNKNOWN 129
/** An international number, which starts with the + sign. */
#define BLE_BR_HFP_HF_NUMBER_TYPE_INTERNATIONAL 145
/** @} */

/**
 * @defgroup ble_br_hfp_hf_codecs Codecs of the audio connection
 * @{
 */
/** CVSD: narrow band speech, coded by the controller. */
#define BLE_BR_HFP_HF_CODEC_CVSD 1
/** mSBC: wide band speech, coded by the application. */
#define BLE_BR_HFP_HF_CODEC_MSBC 2
/** @} */

/**
 * @defgroup ble_br_hfp_hf_air_modes Coding of the audio on air
 * @{
 */
/** u-law log. */
#define BLE_BR_HFP_HF_AIR_MODE_ULAW 0
/** A-law log. */
#define BLE_BR_HFP_HF_AIR_MODE_ALAW 1
/** CVSD. */
#define BLE_BR_HFP_HF_AIR_MODE_CVSD 2
/** Transparent data, which mSBC goes as. */
#define BLE_BR_HFP_HF_AIR_MODE_TRANSPARENT 3
/** @} */

/**
 * @defgroup ble_br_hfp_hf_indicators Indicators of the audio gateway
 * @{
 */
/** Whether there is phone service: 0 or 1. */
#define BLE_BR_HFP_HF_IND_SERVICE 0
/** Whether a call is active: 0 or 1. */
#define BLE_BR_HFP_HF_IND_CALL 1
/** Call being set up: 0 none, 1 incoming, 2 outgoing, 3 remote alerted. */
#define BLE_BR_HFP_HF_IND_CALLSETUP 2
/** Held calls: 0 none, 1 held and active, 2 held only. */
#define BLE_BR_HFP_HF_IND_CALLHELD 3
/** Signal strength: 0 to 5. */
#define BLE_BR_HFP_HF_IND_SIGNAL 4
/** Whether the phone roams: 0 or 1. */
#define BLE_BR_HFP_HF_IND_ROAM 5
/** Battery charge of the phone: 0 to 5. */
#define BLE_BR_HFP_HF_IND_BATTCHG 6
/** Number of indicators. */
#define BLE_BR_HFP_HF_IND_COUNT 7
/** @} */

/**
 * @defgroup ble_br_hfp_hf_events Hands-Free events
 * @{
 */
/** The service level connection is up, or could not be set up. */
#define BLE_BR_HFP_HF_EVENT_CONNECT 0
/** The service level connection ended. */
#define BLE_BR_HFP_HF_EVENT_DISCONNECT 1
/**
 * An indicator of the audio gateway changed. The values the indicators have
 * as the service level connection comes up are told right after
 * BLE_BR_HFP_HF_EVENT_CONNECT.
 */
#define BLE_BR_HFP_HF_EVENT_INDICATOR 2
/** An incoming call rings. */
#define BLE_BR_HFP_HF_EVENT_RING 3
/** Number of the calling party. */
#define BLE_BR_HFP_HF_EVENT_CLIP 4
/** The audio connection is up, or could not be set up. */
#define BLE_BR_HFP_HF_EVENT_AUDIO_CONNECT 5
/** The audio connection ended. */
#define BLE_BR_HFP_HF_EVENT_AUDIO_DISCONNECT 6
/** The audio gateway set the speaker gain. */
#define BLE_BR_HFP_HF_EVENT_VOLUME 7
/** The audio gateway answered a command, or did not in time. */
#define BLE_BR_HFP_HF_EVENT_CMD_COMPLETE 8
/** The audio gateway set the microphone gain. */
#define BLE_BR_HFP_HF_EVENT_MIC_GAIN 9
/**
 * Whether the audio gateway sends its ring tone over the audio connection.
 * Told when the service level connection comes up with an audio gateway
 * that does, and each time the audio gateway changes it.
 */
#define BLE_BR_HFP_HF_EVENT_INBAND_RING 10
/** The controllers changed the packets of the audio connection. */
#define BLE_BR_HFP_HF_EVENT_AUDIO_CHANGE 11
/** @} */

/** The commands of the application the audio gateway answers. */
enum ble_br_hfp_hf_cmd {
    /** ble_br_hfp_hf_answer(). */
    BLE_BR_HFP_HF_CMD_ANSWER,
    /** ble_br_hfp_hf_hangup(). */
    BLE_BR_HFP_HF_CMD_HANGUP,
    /** ble_br_hfp_hf_dial(). */
    BLE_BR_HFP_HF_CMD_DIAL,
    /** ble_br_hfp_hf_redial(). */
    BLE_BR_HFP_HF_CMD_REDIAL,
    /** ble_br_hfp_hf_send_dtmf(). */
    BLE_BR_HFP_HF_CMD_DTMF,
    /** ble_br_hfp_hf_set_volume(). */
    BLE_BR_HFP_HF_CMD_VOLUME,
    /** ble_br_hfp_hf_set_mic_gain(). */
    BLE_BR_HFP_HF_CMD_MIC_GAIN,
    /** ble_br_hfp_hf_nrec_disable(). */
    BLE_BR_HFP_HF_CMD_NREC,
    /** ble_br_hfp_hf_send_at(). */
    BLE_BR_HFP_HF_CMD_AT,
};

/** A Hands-Free event. */
struct ble_br_hfp_hf_event {
    /** Which event, a BLE_BR_HFP_HF_EVENT code. */
    uint8_t type;
    /** ACL connection of the audio gateway. */
    uint16_t conn_handle;

    union {
        /** BLE_BR_HFP_HF_EVENT_CONNECT. */
        struct {
            /** 0 on success, a host error code otherwise. */
            int status;
        } connect;

        /** BLE_BR_HFP_HF_EVENT_INDICATOR. */
        struct {
            /** Which indicator, a BLE_BR_HFP_HF_IND code. */
            uint8_t id;
            /** Its value. */
            uint8_t value;
        } indicator;

        /** BLE_BR_HFP_HF_EVENT_CLIP. */
        struct {
            /** The number, empty if withheld; cut if it is too long. */
            char number[BLE_BR_HFP_HF_NUMBER_MAX_LEN + 1];
            /**
             * Its type as the audio gateway gave it, such as a
             * BLE_BR_HFP_HF_NUMBER_TYPE code.
             */
            uint8_t type;
        } clip;

        /** BLE_BR_HFP_HF_EVENT_AUDIO_CONNECT. */
        struct {
            /**
             * 0 on success;
             * BLE_HS_EDONE if the application gave the audio back as it
             * was set up;
             * another host error code otherwise.
             */
            int status;
            /** Synchronous connection handle, valid on success. */
            uint16_t sco_handle;
            /** Codec of the audio, a BLE_BR_HFP_HF_CODEC id, on success. */
            uint8_t codec;
            /**
             * How the controller codes the audio on air, a
             * BLE_BR_HFP_HF_AIR_MODE code, on success.
             */
            uint8_t air_mode;
            /** Largest packet the peer sends, in bytes, on success. */
            uint16_t rx_pkt_len;
            /** Largest packet the controller sends, in bytes, on success. */
            uint16_t tx_pkt_len;
        } audio_connect;

        /** BLE_BR_HFP_HF_EVENT_AUDIO_DISCONNECT. */
        struct {
            /** Synchronous connection handle. */
            uint16_t sco_handle;
        } audio_disconnect;

        /** BLE_BR_HFP_HF_EVENT_VOLUME. */
        struct {
            /** Speaker gain, 0 to BLE_BR_HFP_HF_VOLUME_MAX. */
            uint8_t gain;
        } volume;

        /** BLE_BR_HFP_HF_EVENT_CMD_COMPLETE. */
        struct {
            /**
             * 0 if the audio gateway accepted the command;
             * BLE_HS_EREJECT if it refused it;
             * BLE_HS_ETIMEOUT if it did not answer in time: the service
             * level connection stays;
             * another host error code if the command could not be sent.
             */
            int status;
            /** Whether the audio gateway gave the reason of its refusal. */
            bool has_cme_error;
            /** The reason, a code of the +CME ERROR result. */
            uint16_t cme_error;
            /** The command that is answered, an enum ble_br_hfp_hf_cmd. */
            uint8_t cmd;
        } cmd_complete;

        /** BLE_BR_HFP_HF_EVENT_MIC_GAIN. */
        struct {
            /** Microphone gain, 0 to BLE_BR_HFP_HF_VOLUME_MAX. */
            uint8_t gain;
        } mic_gain;

        /** BLE_BR_HFP_HF_EVENT_INBAND_RING. */
        struct {
            /** Whether the ring tone comes over the audio connection. */
            bool enabled;
        } inband_ring;

        /** BLE_BR_HFP_HF_EVENT_AUDIO_CHANGE. */
        struct {
            /** Synchronous connection handle. */
            uint16_t sco_handle;
            /** Largest packet the peer sends, in bytes. */
            uint16_t rx_pkt_len;
            /** Largest packet the controller sends, in bytes. */
            uint16_t tx_pkt_len;
        } audio_change;
    };
};

/**
 * Hands-Free event callback, called from the host task.
 *
 * @param event                 The event.
 * @param arg                   Argument given on registration.
 */
typedef void ble_br_hfp_hf_event_fn(const struct ble_br_hfp_hf_event *event,
                                    void *arg);

/**
 * Register the Hands-Free service, which audio gateways can then connect
 * to. Call it once, before the host starts.
 *
 * @param cb                    The callback that receives the events.
 * @param cb_arg                Its argument.
 *
 * @return                      0 on success, a host error code otherwise.
 */
int ble_br_hfp_hf_init(ble_br_hfp_hf_event_fn *cb, void *cb_arg);

/**
 * Connect to the audio gateway of a peer, securing the connection first if
 * needed. The result comes with BLE_BR_HFP_HF_EVENT_CONNECT.
 *
 * @param conn_handle           ACL connection to the peer.
 *
 * @return                      0 on success;
 *                              BLE_HS_EALREADY if there is a connection
 *                              with its audio gateway, or one coming up;
 *                              BLE_HS_ENOMEM if there are
 *                              BLE_BREDR_HFP_HF_MAX_CONNECTIONS already;
 *                              another host error code otherwise.
 */
int ble_br_hfp_hf_connect(uint16_t conn_handle);

/**
 * End the service level connection.
 *
 * @param conn_handle           ACL connection of the audio gateway.
 *
 * @return                      0 on success, a host error code otherwise.
 */
int ble_br_hfp_hf_disconnect(uint16_t conn_handle);

/**
 * Answer the incoming call. The result comes with
 * BLE_BR_HFP_HF_EVENT_CMD_COMPLETE, as the one of each command the audio
 * gateway is sent.
 *
 * @param conn_handle           ACL connection of the audio gateway.
 *
 * @return                      0 on success, a host error code otherwise.
 */
int ble_br_hfp_hf_answer(uint16_t conn_handle);

/**
 * Reject the incoming call, or end the one set up or active.
 *
 * @param conn_handle           ACL connection of the audio gateway.
 *
 * @return                      0 on success, a host error code otherwise.
 */
int ble_br_hfp_hf_hangup(uint16_t conn_handle);

/**
 * Place a call.
 *
 * @param conn_handle           ACL connection of the audio gateway.
 * @param number                The number to call, at most
 *                              BLE_BR_HFP_HF_NUMBER_MAX_LEN characters.
 *
 * @return                      0 on success, a host error code otherwise.
 */
int ble_br_hfp_hf_dial(uint16_t conn_handle, const char *number);

/**
 * Call the number that was called last.
 *
 * @param conn_handle           ACL connection of the audio gateway.
 *
 * @return                      0 on success, a host error code otherwise.
 */
int ble_br_hfp_hf_redial(uint16_t conn_handle);

/**
 * Send a DTMF tone during a call.
 *
 * @param conn_handle           ACL connection of the audio gateway.
 * @param digit                 The tone: one of 0 to 9, *, # and A to D.
 *
 * @return                      0 on success;
 *                              BLE_HS_EINVAL if the digit is none of them;
 *                              another host error code otherwise.
 */
int ble_br_hfp_hf_send_dtmf(uint16_t conn_handle, char digit);

/**
 * Send a command the host has no function for. The audio gateway may answer
 * with more than a result: only the result is told.
 *
 * @param conn_handle           ACL connection of the audio gateway.
 * @param at                    The command, such as "AT+CNUM": it starts
 *                              with AT, has at most BLE_BR_HFP_HF_AT_MAX_LEN
 *                              printable characters and no carriage return,
 *                              which the host adds.
 *
 * @return                      0 on success;
 *                              BLE_HS_EINVAL if the command is not so;
 *                              another host error code otherwise.
 */
int ble_br_hfp_hf_send_at(uint16_t conn_handle, const char *at);

/**
 * Tell the audio gateway the speaker gain. The host keeps the gain: without
 * a service level connection that is all the call does, and the audio
 * gateway is told once one is up, as it is each time one comes up later.
 * A gain the audio gateway sets takes the place of the one kept. The gain
 * is the one of the device, whichever audio gateway it is connected to.
 *
 * @param conn_handle           ACL connection of the audio gateway, or
 *                              BLE_HS_CONN_HANDLE_NONE for the gain to be
 *                              kept only; of no use without a service level
 *                              connection.
 * @param gain                  The gain, 0 to BLE_BR_HFP_HF_VOLUME_MAX.
 *
 * @return                      0 on success;
 *                              BLE_HS_ENOTCONN if there is no such ACL
 *                              connection: the gain is not kept;
 *                              another host error code otherwise.
 */
int ble_br_hfp_hf_set_volume(uint16_t conn_handle, uint8_t gain);

/**
 * Tell the audio gateway the microphone gain. The host keeps the gain as
 * it does the speaker gain: see ble_br_hfp_hf_set_volume().
 *
 * @param conn_handle           ACL connection of the audio gateway, or
 *                              BLE_HS_CONN_HANDLE_NONE for the gain to be
 *                              kept only; of no use without a service level
 *                              connection.
 * @param gain                  The gain, 0 to BLE_BR_HFP_HF_VOLUME_MAX.
 *
 * @return                      0 on success;
 *                              BLE_HS_ENOTCONN if there is no such ACL
 *                              connection: the gain is not kept;
 *                              another host error code otherwise.
 */
int ble_br_hfp_hf_set_mic_gain(uint16_t conn_handle, uint8_t gain);

/**
 * Ask the audio gateway to turn its echo cancelling and noise reduction
 * off, for a device that does them itself. It stays so until the service
 * level connection ends. The result comes with
 * BLE_BR_HFP_HF_EVENT_CMD_COMPLETE. Needs BLE_BREDR_HFP_HF_ECNR.
 *
 * @param conn_handle           ACL connection of the audio gateway.
 *
 * @return                      0 on success;
 *                              BLE_HS_ENOTSUP if BLE_BREDR_HFP_HF_ECNR is
 *                              off or the audio gateway does neither;
 *                              BLE_HS_ENOTCONN if there is no service level
 *                              connection;
 *                              another host error code otherwise.
 */
int ble_br_hfp_hf_nrec_disable(uint16_t conn_handle);

/**
 * Take the audio of the call. The result comes with
 * BLE_BR_HFP_HF_EVENT_AUDIO_CONNECT. With an audio gateway that negotiates
 * the codec, the audio gateway is asked to set the audio connection up: the
 * status is BLE_HS_ETIMEOUT if it agrees and then does not, and no other
 * request is taken until the result. With any other audio gateway the host
 * sets the audio connection up, with the settings of the profile from the
 * preferred one down until the controllers agree to one. If the service
 * level connection ends first, the result comes before
 * BLE_BR_HFP_HF_EVENT_DISCONNECT, with a status other than 0.
 *
 * @param conn_handle           ACL connection of the audio gateway.
 *
 * @return                      0 on success;
 *                              BLE_HS_EALREADY if the audio is up or was
 *                              asked for already;
 *                              another host error code otherwise.
 */
int ble_br_hfp_hf_audio_connect(uint16_t conn_handle);

/**
 * Give the audio of the call back to the audio gateway. While the audio
 * connection is set up, by the host or by the audio gateway, or the audio
 * gateway was asked for it, this gives it up: the result of the setup then
 * comes with a status other than 0.
 *
 * @param conn_handle           ACL connection of the audio gateway.
 *
 * @return                      0 on success, a host error code otherwise.
 */
int ble_br_hfp_hf_audio_disconnect(uint16_t conn_handle);

#ifdef __cplusplus
}
#endif

/**
 * @}
 */

#endif
