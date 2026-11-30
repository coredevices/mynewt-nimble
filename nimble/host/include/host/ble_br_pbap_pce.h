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

#ifndef H_BLE_BR_PBAP_PCE_
#define H_BLE_BR_PBAP_PCE_

/**
 * @brief Bluetooth Host Phone Book Access Profile, client role
 * @defgroup bt_host_br_pbap_pce Bluetooth Host Phone Book Access Profile, client role
 * @ingroup bt_host
 *
 * Pulls the phone books and the call histories of a server, a phone, a
 * piece at a time: the application parses the vCards and the listings
 * itself. One operation runs at a time with a server. The connection goes
 * over L2CAP if BLE_BREDR_L2CAP_ERTM is set and the server takes it, over
 * RFCOMM otherwise.
 *
 * There may be a connection with up to BLE_BREDR_PBAP_PCE_MAX_CONNECTIONS
 * servers at a time, each told apart by its ACL connection.
 *
 * The pieces of an object come as fast as the server sends them, unless
 * the application asks for each with ble_br_pbap_pce_set_flow_control().
 * @{
 */

#include <stdbool.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

/** Longest object, folder or entry name, in bytes. */
#define BLE_BR_PBAP_PCE_NAME_MAX_LEN 32

/** Longest text to search a listing for, in bytes. */
#define BLE_BR_PBAP_PCE_SEARCH_MAX_LEN 32

/** List count that stands for no limit. */
#define BLE_BR_PBAP_PCE_LIST_COUNT_ALL 0xffff

/**
 * @defgroup ble_br_pbap_pce_formats vCard formats
 * @{
 */
/** vCard 2.1. */
#define BLE_BR_PBAP_PCE_FORMAT_VCARD21 0
/** vCard 3.0. */
#define BLE_BR_PBAP_PCE_FORMAT_VCARD30 1
/** @} */

/**
 * @defgroup ble_br_pbap_pce_filters vCard attributes of a filter
 *
 * A filter of 0 asks for all the attributes.
 * @{
 */
/** vCard version. */
#define BLE_BR_PBAP_PCE_FILTER_VERSION (1ULL << 0)
/** Formatted name. */
#define BLE_BR_PBAP_PCE_FILTER_FN (1ULL << 1)
/** Structured name. */
#define BLE_BR_PBAP_PCE_FILTER_N (1ULL << 2)
/** Photograph. */
#define BLE_BR_PBAP_PCE_FILTER_PHOTO (1ULL << 3)
/** Phone numbers. */
#define BLE_BR_PBAP_PCE_FILTER_TEL (1ULL << 7)
/** Time stamp and kind of a call. */
#define BLE_BR_PBAP_PCE_FILTER_CALL_DATETIME (1ULL << 28)
/** @} */

/**
 * @defgroup ble_br_pbap_pce_orders Orders of a listing
 * @{
 */
/** By handle. */
#define BLE_BR_PBAP_PCE_ORDER_INDEXED 0
/** By name. */
#define BLE_BR_PBAP_PCE_ORDER_ALPHABETICAL 1
/** By sound. */
#define BLE_BR_PBAP_PCE_ORDER_PHONETICAL 2
/** @} */

/**
 * @defgroup ble_br_pbap_pce_search_attrs Attributes a listing is searched by
 * @{
 */
/** Name. */
#define BLE_BR_PBAP_PCE_SEARCH_NAME 0
/** Phone number. */
#define BLE_BR_PBAP_PCE_SEARCH_NUMBER 1
/** Sound. */
#define BLE_BR_PBAP_PCE_SEARCH_SOUND 2
/** @} */

/**
 * @defgroup ble_br_pbap_pce_transports What a connection goes over
 * @{
 */
/** RFCOMM. */
#define BLE_BR_PBAP_PCE_TRANSPORT_RFCOMM 0
/** L2CAP, where objects come faster. */
#define BLE_BR_PBAP_PCE_TRANSPORT_L2CAP 1
/** @} */

/**
 * @defgroup ble_br_pbap_pce_events Phone Book Access events
 * @{
 */
/** The connection to the server is up, or could not be set up. */
#define BLE_BR_PBAP_PCE_EVENT_CONNECT 0
/** The connection to the server ended. */
#define BLE_BR_PBAP_PCE_EVENT_DISCONNECT 1
/** A piece of the object being pulled. */
#define BLE_BR_PBAP_PCE_EVENT_DATA 2
/** The operation ended. */
#define BLE_BR_PBAP_PCE_EVENT_COMPLETE 3
/** @} */

/**
 * @defgroup ble_br_pbap_pce_complete_flags Values the server gave
 * @{
 */
/** The size of the phone book is valid. */
#define BLE_BR_PBAP_PCE_COMPLETE_F_PHONEBOOK_SIZE 0x01
/** The number of new missed calls is valid. */
#define BLE_BR_PBAP_PCE_COMPLETE_F_NEW_MISSED_CALLS 0x02
/** @} */

/** A Phone Book Access event. */
struct ble_br_pbap_pce_event {
    /** Which event, a BLE_BR_PBAP_PCE_EVENT code. */
    uint8_t type;
    /** ACL connection of the server. */
    uint16_t conn_handle;

    union {
        /** BLE_BR_PBAP_PCE_EVENT_CONNECT. */
        struct {
            /** 0 on success, a host error code otherwise. */
            int status;
            /**
             * What the connection goes over, a
             * BLE_BR_PBAP_PCE_TRANSPORT code; valid on success.
             */
            uint8_t transport;
        } connect;

        /** BLE_BR_PBAP_PCE_EVENT_DISCONNECT. */
        struct {
            /**
             * 0 if the application ended the connection, a host error code
             * otherwise: BLE_HS_ETIMEOUT if the server stopped answering,
             * BLE_HS_ENOTCONN if the link to it or the ACL connection is
             * gone, BLE_HS_EBADDATA if it sent what makes no sense.
             */
            int reason;
        } disconnect;

        /** BLE_BR_PBAP_PCE_EVENT_DATA. */
        struct {
            /** The piece, only valid during the call. */
            const uint8_t *data;
            /** Its length. */
            uint16_t len;
        } data;

        /** BLE_BR_PBAP_PCE_EVENT_COMPLETE. */
        struct {
            /**
             * 0 on success, a host error code otherwise: BLE_HS_ENOENT if
             * the server has no such object, BLE_HS_EAUTHEN or
             * BLE_HS_EAUTHOR if it denies the access, BLE_HS_EAGAIN if it
             * cannot serve now, BLE_HS_EPREEMPTED if the operation was
             * aborted.
             */
            int status;
            /** Which of the values below the server gave. */
            uint8_t flags;
            /** Number of entries of the phone book or the listing. */
            uint16_t phonebook_size;
            /** Number of missed calls not looked at yet. */
            uint8_t new_missed_calls;
        } complete;
    };
};

/**
 * What to pull of a phone book.
 *
 * @note One that is all zeros pulls no entry: it only asks for the size of
 * the phone book, which ble_br_pbap_pce_pull_phonebook_size() does by name.
 * Set max_list_count to pull entries.
 */
struct ble_br_pbap_pce_pull_params {
    /** Attributes of the vCards, BLE_BR_PBAP_PCE_FILTER bits; 0 for all. */
    uint64_t filter;
    /** Format of the vCards, a BLE_BR_PBAP_PCE_FORMAT code. */
    uint8_t format;
    /**
     * Most entries to get. 0 gets none and only asks for the size of the
     * phone book; BLE_BR_PBAP_PCE_LIST_COUNT_ALL for no limit.
     */
    uint16_t max_list_count;
    /** First entry to get, from 0. */
    uint16_t list_start_offset;
};

/**
 * What to pull of the listing of a folder.
 *
 * @note One that is all zeros pulls no entry: it only asks for the size of
 * the listing. Set max_list_count to pull entries.
 */
struct ble_br_pbap_pce_listing_params {
    /** Order of the entries, a BLE_BR_PBAP_PCE_ORDER code. */
    uint8_t order;
    /** What search_value is compared with, a BLE_BR_PBAP_PCE_SEARCH code. */
    uint8_t search_attr;
    /**
     * Text the entries have to match, in UTF-8, at most
     * BLE_BR_PBAP_PCE_SEARCH_MAX_LEN bytes; NULL or empty for all entries.
     */
    const char *search_value;
    /**
     * Most entries to get. 0 gets none and only asks for the size of the
     * listing; BLE_BR_PBAP_PCE_LIST_COUNT_ALL for no limit.
     */
    uint16_t max_list_count;
    /** First entry to get, from 0. */
    uint16_t list_start_offset;
};

/**
 * Phone Book Access event callback, called from the host task.
 *
 * @param event                 The event.
 * @param arg                   Argument given on registration.
 */
typedef void ble_br_pbap_pce_event_fn(const struct ble_br_pbap_pce_event *event,
                                      void *arg);

/**
 * Register the service record of the client. Call it once, before the host
 * starts.
 *
 * @param cb                    The callback that receives the events.
 * @param cb_arg                Its argument.
 *
 * @return                      0 on success, a host error code otherwise.
 */
int ble_br_pbap_pce_init(ble_br_pbap_pce_event_fn *cb, void *cb_arg);

/**
 * Connect to the phone book server of a peer, securing the connection first
 * if needed. The result comes with BLE_BR_PBAP_PCE_EVENT_CONNECT, which may
 * take as long as the user of the peer takes to allow the access.
 *
 * A server that asks the client to authenticate itself with a password is
 * not supported: the connection fails with BLE_HS_EAUTHEN.
 *
 * @param conn_handle           ACL connection to the peer.
 *
 * @return                      0 on success;
 *                              BLE_HS_EALREADY if there is a connection
 *                              with its server, or one coming up;
 *                              BLE_HS_EBUSY if the connection with its
 *                              server just ended and the application was
 *                              not told all of it yet: once it gets
 *                              BLE_BR_PBAP_PCE_EVENT_DISCONNECT, or
 *                              BLE_BR_PBAP_PCE_EVENT_CONNECT with an error,
 *                              it can connect again, from the callback too;
 *                              BLE_HS_ENOMEM if there are
 *                              BLE_BREDR_PBAP_PCE_MAX_CONNECTIONS already;
 *                              another host error code otherwise.
 */
int ble_br_pbap_pce_connect(uint16_t conn_handle);

/**
 * End the connection to the server, and the operation in course if any.
 * BLE_BR_PBAP_PCE_EVENT_DISCONNECT tells when it ended.
 *
 * With no operation in course the server is told the session ends, and the
 * link to it is closed once it answers. With one in course the link is
 * closed at once and the server is told nothing: neither that the operation
 * stops nor that the session ends. The operation ends with
 * BLE_HS_EPREEMPTED. To end the session in order, stop the operation with
 * ble_br_pbap_pce_abort() and disconnect once it completes.
 *
 * @param conn_handle           ACL connection of the server.
 *
 * @return                      0 on success, a host error code otherwise.
 */
int ble_br_pbap_pce_disconnect(uint16_t conn_handle);

/**
 * Pull a phone book or a call history. Its vCards come in pieces with
 * BLE_BR_PBAP_PCE_EVENT_DATA, then BLE_BR_PBAP_PCE_EVENT_COMPLETE.
 *
 * @param conn_handle           ACL connection of the server.
 * @param name                  Path of the object from the root folder,
 *                              "telecom/pb.vcf" for the main phone book; at
 *                              most BLE_BR_PBAP_PCE_NAME_MAX_LEN bytes.
 * @param params                What to pull; NULL for all the entries with
 *                              all their attributes, as vCard 2.1.
 *
 * @return                      0 on success, BLE_HS_EBUSY if an operation
 *                              is in course, another host error code
 *                              otherwise.
 */
int ble_br_pbap_pce_pull_phonebook(uint16_t conn_handle, const char *name,
                                   const struct ble_br_pbap_pce_pull_params *params);

/**
 * Ask for the number of entries of a phone book or a call history, and for
 * the number of new missed calls of a missed call history, with none of
 * the entries. They come with BLE_BR_PBAP_PCE_EVENT_COMPLETE.
 *
 * @param conn_handle           ACL connection of the server.
 * @param name                  Path of the object from the root folder, as
 *                              for ble_br_pbap_pce_pull_phonebook().
 *
 * @return                      0 on success, BLE_HS_EBUSY if an operation
 *                              is in course, another host error code
 *                              otherwise.
 */
int ble_br_pbap_pce_pull_phonebook_size(uint16_t conn_handle, const char *name);

/**
 * Pull the listing of a folder, an XML object with the handle and the name
 * of each entry. It comes in pieces with BLE_BR_PBAP_PCE_EVENT_DATA, then
 * BLE_BR_PBAP_PCE_EVENT_COMPLETE.
 *
 * @param conn_handle           ACL connection of the server.
 * @param folder                Path of the folder from the root folder,
 *                              "telecom/pb" for the main phone book; at
 *                              most BLE_BR_PBAP_PCE_NAME_MAX_LEN bytes.
 * @param params                What to pull; NULL for all the entries, by
 *                              handle.
 *
 * @return                      0 on success, BLE_HS_EBUSY if an operation
 *                              is in course, another host error code
 *                              otherwise.
 */
int ble_br_pbap_pce_pull_vcard_listing(uint16_t conn_handle, const char *folder,
                                       const struct ble_br_pbap_pce_listing_params *params);

/**
 * Pull one entry of a folder. Its vCard comes in pieces with
 * BLE_BR_PBAP_PCE_EVENT_DATA, then BLE_BR_PBAP_PCE_EVENT_COMPLETE.
 *
 * @param conn_handle           ACL connection of the server.
 * @param folder                Path of the folder from the root folder; at
 *                              most BLE_BR_PBAP_PCE_NAME_MAX_LEN bytes.
 * @param entry_name            Name of the entry as its listing gives it,
 *                              "1.vcf"; at most
 *                              BLE_BR_PBAP_PCE_NAME_MAX_LEN bytes.
 * @param filter                Attributes of the vCard,
 *                              BLE_BR_PBAP_PCE_FILTER bits; 0 for all.
 * @param format                Format of the vCard, a
 *                              BLE_BR_PBAP_PCE_FORMAT code.
 *
 * @return                      0 on success, BLE_HS_EBUSY if an operation
 *                              is in course, another host error code
 *                              otherwise.
 */
int ble_br_pbap_pce_pull_vcard_entry(uint16_t conn_handle, const char *folder,
                                     const char *entry_name, uint64_t filter,
                                     uint8_t format);

/**
 * Stop the operation in course. No more of the object comes, and
 * BLE_BR_PBAP_PCE_EVENT_COMPLETE tells when the server is ready for another
 * operation. A server that was sending on its own, over L2CAP, is given a
 * second to settle first.
 *
 * @param conn_handle           ACL connection of the server.
 *
 * @return                      0 on success, BLE_HS_ENOENT if no operation
 *                              is in course, another host error code
 *                              otherwise.
 */
int ble_br_pbap_pce_abort(uint16_t conn_handle);

/**
 * Choose who paces the pieces of an object. By default they come as fast
 * as the server sends them, so the application has to be done with each by
 * the time its callback returns.
 *
 * If the application paces them, nothing follows a
 * BLE_BR_PBAP_PCE_EVENT_DATA event until it calls ble_br_pbap_pce_next():
 * not the next piece, which the server is not asked for meanwhile, and not
 * BLE_BR_PBAP_PCE_EVENT_COMPLETE after the last one. The piece itself is
 * still only valid during the callback. The server gets no time limit to
 * answer while it waits for the application, which has none either: a
 * server may give up on a client that takes too long.
 *
 * The choice lasts until the connection ends. A server that does not hold
 * back when asked to, over L2CAP, loses the connection.
 *
 * @param conn_handle           ACL connection of the server, connected or
 *                              being connected.
 * @param manual                Whether the application asks for each
 *                              piece.
 *
 * @return                      0 on success, BLE_HS_EBUSY if an operation
 *                              is in course, another host error code
 *                              otherwise.
 */
int ble_br_pbap_pce_set_flow_control(uint16_t conn_handle, bool manual);

/**
 * Take what follows the last BLE_BR_PBAP_PCE_EVENT_DATA event, for an
 * application that paces the pieces of an object. It may be called from
 * the callback that gets the event, or at any time later, from any task.
 *
 * @param conn_handle           ACL connection of the server.
 *
 * @return                      0 on success, BLE_HS_EALREADY if nothing
 *                              waits for it, another host error code
 *                              otherwise.
 */
int ble_br_pbap_pce_next(uint16_t conn_handle);

#ifdef __cplusplus
}
#endif

/**
 * @}
 */

#endif
