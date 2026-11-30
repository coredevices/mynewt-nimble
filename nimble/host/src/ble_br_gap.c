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
#include "host/ble_hs.h"
#include "ble_hs_priv.h"
#include "ble_br_priv.h"

#define BLE_BR_GAP_EIR_MAX_UUIDS 4

static ble_br_gap_event_fn *ble_br_gap_cb;
static void *ble_br_gap_cb_arg;

static char ble_br_gap_name[BLE_BR_GAP_NAME_MAX_LEN + 1] = "nimble";
static uint32_t ble_br_gap_cod;
static uint8_t ble_br_gap_scan_mode;
static uint16_t ble_br_gap_eir_uuids[BLE_BR_GAP_EIR_MAX_UUIDS];
static uint8_t ble_br_gap_eir_num_uuids;
static uint64_t ble_br_gap_features;
static bool ble_br_gap_pairable;

static void
ble_br_gap_event(const struct ble_br_gap_event *event)
{
    if (ble_br_gap_cb != NULL) {
        ble_br_gap_cb(event, ble_br_gap_cb_arg);
    }
}

struct ble_br_gap_event_cb_arg {
    ble_br_gap_event_fn *cb;
    void *cb_arg;
};

static int
ble_br_gap_set_event_cb_call(void *arg)
{
    struct ble_br_gap_event_cb_arg *args = arg;

    ble_br_gap_cb = args->cb;
    ble_br_gap_cb_arg = args->cb_arg;

    return 0;
}

void
ble_br_gap_set_event_cb(ble_br_gap_event_fn *cb, void *cb_arg)
{
    struct ble_br_gap_event_cb_arg args = {
        .cb = cb,
        .cb_arg = cb_arg,
    };

    ble_br_hs_call(ble_br_gap_set_event_cb_call, &args);
}

int
ble_br_gap_call(ble_br_gap_call_fn *fn, void *arg)
{
    return ble_br_hs_call(fn, arg);
}

uint64_t
ble_br_gap_local_features(void)
{
    return ble_br_gap_features;
}

static void
ble_br_gap_link_key_addr(ble_addr_t *out_addr, const uint8_t *addr)
{
    out_addr->type = BLE_ADDR_PUBLIC;
    memcpy(out_addr->val, addr, BLE_DEV_ADDR_LEN);
}

static int
ble_br_gap_link_key_find(const uint8_t *addr,
                         struct ble_store_value_br_link_key *out_value)
{
    struct ble_store_key_br_link_key key;

    memset(&key, 0, sizeof(key));
    ble_br_gap_link_key_addr(&key.peer_addr, addr);

    return ble_store_read_br_link_key(&key, out_value);
}

/* The keys are kept by the store, next to the LE ones of the peer */
static int
ble_br_gap_link_key_store(const uint8_t *addr, const uint8_t *key, uint8_t key_type)
{
    struct ble_store_value_br_link_key value;

    memset(&value, 0, sizeof(value));
    ble_br_gap_link_key_addr(&value.peer_addr, addr);
    memcpy(value.key, key, sizeof(value.key));
    value.key_type = key_type;

    return ble_store_write_br_link_key(&value);
}

static bool
ble_br_gap_key_type_authenticated(uint8_t key_type)
{
    return key_type == BLE_HCI_LINK_KEY_TYPE_AUTH_P192 ||
           key_type == BLE_HCI_LINK_KEY_TYPE_AUTH_P256;
}

/* A key that was not authenticated never takes the place of one that was */
static bool
ble_br_gap_link_key_weaker(const uint8_t *addr, uint8_t key_type)
{
    struct ble_store_value_br_link_key value;

    if (ble_br_gap_key_type_authenticated(key_type)) {
        return false;
    }

    return ble_br_gap_link_key_find(addr, &value) == 0 &&
           ble_br_gap_key_type_authenticated(value.key_type);
}

static void
ble_br_gap_link_key_event(const uint8_t *addr, const uint8_t *key, uint8_t key_type)
{
    struct ble_br_gap_event event;

    memset(&event, 0, sizeof(event));
    event.type = BLE_BR_GAP_EVENT_LINK_KEY;
    memcpy(event.link_key.addr, addr, BLE_DEV_ADDR_LEN);
    memcpy(event.link_key.key, key, BLE_BR_GAP_LINK_KEY_LEN);
    event.link_key.key_type = key_type;

    ble_br_gap_event(&event);
}

int
ble_br_gap_derived_link_key(const uint8_t *addr, const uint8_t *key, bool authenticated)
{
    uint8_t key_type;
    int rc;

    key_type = authenticated ? BLE_HCI_LINK_KEY_TYPE_AUTH_P256
                             : BLE_HCI_LINK_KEY_TYPE_UNAUTH_P256;

    if (ble_br_gap_link_key_weaker(addr, key_type)) {
        return BLE_HS_EAUTHEN;
    }

    rc = ble_br_gap_link_key_store(addr, key, key_type);
    if (rc != 0) {
        return rc;
    }

    ble_br_gap_link_key_event(addr, key, key_type);

    return 0;
}

static int
ble_br_gap_wr_name(void)
{
    uint8_t name[BLE_HCI_LOCAL_NAME_LEN];

    memset(name, 0, sizeof(name));
    memcpy(name, ble_br_gap_name, strlen(ble_br_gap_name));

    return ble_br_hs_cmd(BLE_HCI_OGF_CTLR_BASEBAND, BLE_HCI_OCF_CB_WR_LOCAL_NAME,
                         name, sizeof(name), NULL, 0);
}

static int
ble_br_gap_wr_eir(void)
{
    struct ble_hci_cb_wr_eir_cp cmd;
    uint8_t name_len;
    uint8_t *p;
    int i;

    memset(&cmd, 0, sizeof(cmd));
    p = cmd.eir;

    name_len = strlen(ble_br_gap_name);
    *p++ = name_len + 1;
    *p++ = BLE_HCI_EIR_TYPE_NAME_COMPLETE;
    memcpy(p, ble_br_gap_name, name_len);
    p += name_len;

    if (ble_br_gap_eir_num_uuids > 0) {
        *p++ = 1 + 2 * ble_br_gap_eir_num_uuids;
        *p++ = BLE_HCI_EIR_TYPE_UUID16_COMPLETE;
        for (i = 0; i < ble_br_gap_eir_num_uuids; i++) {
            put_le16(p, ble_br_gap_eir_uuids[i]);
            p += 2;
        }
    }

    return ble_br_hs_cmd(BLE_HCI_OGF_CTLR_BASEBAND, BLE_HCI_OCF_CB_WR_EIR,
                         &cmd, sizeof(cmd), NULL, 0);
}

static int
ble_br_gap_wr_cod(void)
{
    uint8_t cod[BLE_HCI_CLASS_OF_DEVICE_LEN];

    put_le24(cod, ble_br_gap_cod);

    return ble_br_hs_cmd(BLE_HCI_OGF_CTLR_BASEBAND, BLE_HCI_OCF_CB_WR_CLASS_OF_DEVICE,
                         cod, sizeof(cod), NULL, 0);
}

static int
ble_br_gap_wr_scan_enable(void)
{
    return ble_br_hs_cmd(BLE_HCI_OGF_CTLR_BASEBAND,
                         BLE_HCI_OCF_CB_WR_SCAN_ENABLE, &ble_br_gap_scan_mode,
                         sizeof(ble_br_gap_scan_mode), NULL, 0);
}

/*
 * Tells a controller with Secure Connections that the host has them too:
 * the controller then uses them with the peers that do.
 */
static int
ble_br_gap_wr_sc_host_supp(void)
{
#if MYNEWT_VAL(BLE_BREDR_SC)
    struct ble_hs_hci_sup_cmd sup_cmd;
    uint8_t supp;
    int rc;

    /* Only a controller with Secure Connections has the command */
    sup_cmd = ble_hs_hci_get_hci_supported_cmd();
    if ((sup_cmd.commands[32] & 0x08) == 0) {
        return 0;
    }

    supp = 1;
    rc = ble_br_hs_cmd(BLE_HCI_OGF_CTLR_BASEBAND, BLE_HCI_OCF_CB_WR_SC_HOST_SUPP,
                       &supp, sizeof(supp), NULL, 0);
    if (rc != 0 && rc != BLE_HS_HCI_ERR(BLE_ERR_UNKNOWN_HCI_CMD) &&
        rc != BLE_HS_HCI_ERR(BLE_ERR_UNSUPPORTED)) {
        return rc;
    }
#endif

    return 0;
}

int
ble_br_gap_startup(void)
{
    struct ble_hci_lp_wr_default_link_policy_cp policy;
    struct ble_hci_ip_rd_loc_supp_feat_rp feat;
    uint8_t ssp_mode;
    int rc;

    rc = ble_br_hs_cmd(BLE_HCI_OGF_INFO_PARAMS, BLE_HCI_OCF_IP_RD_LOC_SUPP_FEAT,
                       NULL, 0, &feat, sizeof(feat));
    if (rc != 0) {
        return rc;
    }
    ble_br_gap_features = le64toh(feat.features);

    ssp_mode = 1;
    rc = ble_br_hs_cmd(BLE_HCI_OGF_CTLR_BASEBAND, BLE_HCI_OCF_CB_WR_SSP_MODE,
                       &ssp_mode, sizeof(ssp_mode), NULL, 0);
    if (rc != 0) {
        return rc;
    }

    rc = ble_br_gap_wr_sc_host_supp();
    if (rc != 0) {
        return rc;
    }

    /*
     * Lets a phone that is central of the LE link be the one here too, and
     * either side put an idle connection in sniff mode
     */
    policy.settings =
        htole16(BLE_HCI_LINK_POLICY_ROLE_SWITCH | BLE_HCI_LINK_POLICY_SNIFF);
    rc = ble_br_hs_cmd(BLE_HCI_OGF_LINK_POLICY, BLE_HCI_OCF_LP_WR_DEFAULT_LINK_POLICY,
                       &policy, sizeof(policy), NULL, 0);
    if (rc != 0 && rc != BLE_HS_HCI_ERR(BLE_ERR_UNKNOWN_HCI_CMD) &&
        rc != BLE_HS_HCI_ERR(BLE_ERR_UNSUPPORTED)) {
        return rc;
    }

    rc = ble_br_gap_wr_cod();
    if (rc != 0) {
        return rc;
    }

    rc = ble_br_gap_wr_name();
    if (rc != 0) {
        return rc;
    }

    rc = ble_br_gap_wr_eir();
    if (rc != 0) {
        return rc;
    }

    return ble_br_gap_wr_scan_enable();
}

int
ble_br_gap_stop(void)
{
    uint8_t mode = BLE_BR_GAP_SCAN_NONE;

    if (ble_br_gap_scan_mode == BLE_BR_GAP_SCAN_NONE) {
        return 0;
    }

    return ble_br_hs_cmd(BLE_HCI_OGF_CTLR_BASEBAND, BLE_HCI_OCF_CB_WR_SCAN_ENABLE,
                         &mode, sizeof(mode), NULL, 0);
}

void
ble_br_gap_reset(void)
{
    ble_br_gap_features = 0;
}

void
ble_br_gap_init(void)
{
    ble_br_gap_cb = NULL;
    ble_br_gap_cb_arg = NULL;
    strcpy(ble_br_gap_name, "nimble");
    ble_br_gap_cod = 0;
    ble_br_gap_scan_mode = BLE_BR_GAP_SCAN_NONE;
    ble_br_gap_eir_num_uuids = 0;
    ble_br_gap_features = 0;
    ble_br_gap_pairable = true;
}

static int
ble_br_gap_set_pairable_call(void *arg)
{
    ble_br_gap_pairable = *(bool *)arg;

    return 0;
}

int
ble_br_gap_set_pairable(bool pairable)
{
    return ble_br_hs_call(ble_br_gap_set_pairable_call, &pairable);
}

static int
ble_br_gap_conn_find_call(void *arg)
{
    struct ble_br_gap_conn_desc *desc = arg;
    struct ble_br_conn *conn;

    conn = ble_br_conn_find(desc->conn_handle);
    if (conn == NULL) {
        return BLE_HS_ENOTCONN;
    }

    memcpy(desc->addr, conn->addr, BLE_DEV_ADDR_LEN);
    desc->sec_state = conn->sec_state;

    return 0;
}

int
ble_br_gap_conn_find(uint16_t conn_handle, struct ble_br_gap_conn_desc *out_desc)
{
    out_desc->conn_handle = conn_handle;

    return ble_br_hs_call(ble_br_gap_conn_find_call, out_desc);
}

static int
ble_br_gap_set_name_call(void *arg)
{
    const char *name = arg;
    int rc;

    if (strlen(name) > BLE_BR_GAP_NAME_MAX_LEN) {
        return BLE_HS_EINVAL;
    }

    strcpy(ble_br_gap_name, name);

    if (!ble_hs_synced() || !ble_br_gap_supported()) {
        return 0;
    }

    rc = ble_br_gap_wr_name();
    if (rc != 0) {
        return rc;
    }

    return ble_br_gap_wr_eir();
}

int
ble_br_gap_set_name(const char *name)
{
    return ble_br_hs_call(ble_br_gap_set_name_call, (void *)name);
}

static int
ble_br_gap_set_cod_call(void *arg)
{
    ble_br_gap_cod = *(uint32_t *)arg;

    if (!ble_hs_synced() || !ble_br_gap_supported()) {
        return 0;
    }

    return ble_br_gap_wr_cod();
}

int
ble_br_gap_set_class_of_device(uint32_t cod)
{
    return ble_br_hs_call(ble_br_gap_set_cod_call, &cod);
}

static int
ble_br_gap_set_scan_mode_call(void *arg)
{
    ble_br_gap_scan_mode = *(uint8_t *)arg;

    if (!ble_hs_synced() || !ble_br_gap_supported()) {
        return 0;
    }

    return ble_br_gap_wr_scan_enable();
}

int
ble_br_gap_set_scan_mode(uint8_t mode)
{
    if (mode & ~(BLE_BR_GAP_SCAN_INQUIRY | BLE_BR_GAP_SCAN_PAGE)) {
        return BLE_HS_EINVAL;
    }

    return ble_br_hs_call(ble_br_gap_set_scan_mode_call, &mode);
}

static int
ble_br_gap_eir_add_uuid16_call(void *arg)
{
    if (ble_br_gap_eir_num_uuids == BLE_BR_GAP_EIR_MAX_UUIDS) {
        return BLE_HS_ENOMEM;
    }

    ble_br_gap_eir_uuids[ble_br_gap_eir_num_uuids++] = *(uint16_t *)arg;

    if (!ble_hs_synced() || !ble_br_gap_supported()) {
        return 0;
    }

    return ble_br_gap_wr_eir();
}

int
ble_br_gap_eir_add_uuid16(uint16_t uuid16)
{
    return ble_br_hs_call(ble_br_gap_eir_add_uuid16_call, &uuid16);
}

static int
ble_br_gap_connect_call(void *arg)
{
    struct ble_hci_lc_create_conn_cp cmd;
    struct ble_br_conn *conn;
    const uint8_t *addr = arg;
    int rc;

    if (!ble_hs_synced() || !ble_br_gap_supported()) {
        return BLE_HS_ENOTSUP;
    }

    if (ble_br_conn_find_by_addr(addr) != NULL) {
        return BLE_HS_EALREADY;
    }

    conn = ble_br_conn_alloc(addr);
    if (conn == NULL) {
        return BLE_HS_ENOMEM;
    }

    memset(&cmd, 0, sizeof(cmd));
    memcpy(cmd.bd_addr, addr, BLE_DEV_ADDR_LEN);
    cmd.pkt_type = htole16(BLE_HCI_ACL_PKT_TYPES);
    cmd.psr_mode = BLE_HCI_PSR_MODE_R1;
    cmd.allow_role_switch = 1;

    rc = ble_br_hs_cmd(BLE_HCI_OGF_LINK_CTRL, BLE_HCI_OCF_CREATE_CONN, &cmd,
                       sizeof(cmd), NULL, 0);
    if (rc != 0) {
        ble_br_conn_free(conn);
    }

    return rc;
}

int
ble_br_gap_connect(const uint8_t *addr)
{
    return ble_br_hs_call(ble_br_gap_connect_call, (void *)addr);
}

struct ble_br_gap_sniff_arg {
    uint16_t conn_handle;
    uint16_t min_interval;
    uint16_t max_interval;
    uint16_t attempt;
    uint16_t timeout;
};

static int
ble_br_gap_sniff_call(void *arg)
{
    struct ble_br_gap_sniff_arg *args = arg;
    struct ble_hci_lp_sniff_mode_cp cmd;

    if (ble_br_conn_find(args->conn_handle) == NULL) {
        return BLE_HS_ENOTCONN;
    }

    cmd.conn_handle = htole16(args->conn_handle);
    cmd.max_interval = htole16(args->max_interval);
    cmd.min_interval = htole16(args->min_interval);
    cmd.attempt = htole16(args->attempt);
    cmd.timeout = htole16(args->timeout);

    return ble_br_hs_cmd(BLE_HCI_OGF_LINK_POLICY, BLE_HCI_OCF_LP_SNIFF_MODE,
                         &cmd, sizeof(cmd), NULL, 0);
}

int
ble_br_gap_sniff(uint16_t conn_handle, uint16_t min_interval,
                 uint16_t max_interval, uint16_t attempt, uint16_t timeout)
{
    struct ble_br_gap_sniff_arg args = {
        .conn_handle = conn_handle,
        .min_interval = min_interval,
        .max_interval = max_interval,
        .attempt = attempt,
        .timeout = timeout,
    };

    return ble_br_hs_call(ble_br_gap_sniff_call, &args);
}

static int
ble_br_gap_exit_sniff_call(void *arg)
{
    struct ble_hci_lp_exit_sniff_mode_cp cmd;
    uint16_t conn_handle = *(uint16_t *)arg;

    if (ble_br_conn_find(conn_handle) == NULL) {
        return BLE_HS_ENOTCONN;
    }

    cmd.conn_handle = htole16(conn_handle);

    return ble_br_hs_cmd(BLE_HCI_OGF_LINK_POLICY, BLE_HCI_OCF_LP_EXIT_SNIFF_MODE,
                         &cmd, sizeof(cmd), NULL, 0);
}

int
ble_br_gap_exit_sniff(uint16_t conn_handle)
{
    return ble_br_hs_call(ble_br_gap_exit_sniff_call, &conn_handle);
}

struct ble_br_gap_sniff_subrating_arg {
    uint16_t conn_handle;
    uint16_t max_latency;
    uint16_t min_remote_timeout;
    uint16_t min_local_timeout;
};

static int
ble_br_gap_sniff_subrating_call(void *arg)
{
    struct ble_br_gap_sniff_subrating_arg *args = arg;
    struct ble_hci_lp_sniff_subrating_cp cmd;
    struct ble_hci_lp_sniff_subrating_rp rsp;

    if (ble_br_conn_find(args->conn_handle) == NULL) {
        return BLE_HS_ENOTCONN;
    }

    cmd.conn_handle = htole16(args->conn_handle);
    cmd.max_latency = htole16(args->max_latency);
    cmd.min_remote_timeout = htole16(args->min_remote_timeout);
    cmd.min_local_timeout = htole16(args->min_local_timeout);

    return ble_br_hs_cmd(BLE_HCI_OGF_LINK_POLICY, BLE_HCI_OCF_LP_SNIFF_SUBRATING,
                         &cmd, sizeof(cmd), &rsp, sizeof(rsp));
}

int
ble_br_gap_sniff_subrating(uint16_t conn_handle, uint16_t max_latency,
                           uint16_t min_remote_timeout, uint16_t min_local_timeout)
{
    struct ble_br_gap_sniff_subrating_arg args = {
        .conn_handle = conn_handle,
        .max_latency = max_latency,
        .min_remote_timeout = min_remote_timeout,
        .min_local_timeout = min_local_timeout,
    };

    return ble_br_hs_call(ble_br_gap_sniff_subrating_call, &args);
}

struct ble_br_gap_terminate_arg {
    uint16_t conn_handle;
    uint8_t hci_reason;
};

static int
ble_br_gap_disconnect(uint16_t handle, uint8_t hci_reason)
{
    struct ble_hci_lc_disconnect_cp cmd;

    cmd.conn_handle = htole16(handle);
    cmd.reason = hci_reason;

    return ble_br_hs_cmd(BLE_HCI_OGF_LINK_CTRL, BLE_HCI_OCF_DISCONNECT_CMD,
                         &cmd, sizeof(cmd), NULL, 0);
}

int
ble_br_gap_terminate_conn(struct ble_br_conn *conn, uint8_t hci_reason)
{
    return ble_br_gap_disconnect(conn->handle, hci_reason);
}

static int
ble_br_gap_terminate_call(void *arg)
{
    struct ble_br_gap_terminate_arg *args = arg;
    struct ble_br_conn *conn;

    conn = ble_br_conn_find(args->conn_handle);
    if (conn == NULL) {
        return BLE_HS_ENOTCONN;
    }

    return ble_br_gap_terminate_conn(conn, args->hci_reason);
}

int
ble_br_gap_terminate(uint16_t conn_handle, uint8_t hci_reason)
{
    struct ble_br_gap_terminate_arg args = {
        .conn_handle = conn_handle,
        .hci_reason = hci_reason,
    };

    return ble_br_hs_call(ble_br_gap_terminate_call, &args);
}

static int
ble_br_gap_set_encrypt(struct ble_br_conn *conn)
{
    struct ble_hci_lc_set_conn_encrypt_cp cmd;

    cmd.conn_handle = htole16(conn->handle);
    cmd.enable = 1;

    return ble_br_hs_cmd(BLE_HCI_OGF_LINK_CTRL, BLE_HCI_OCF_SET_CONN_ENCRYPT,
                         &cmd, sizeof(cmd), NULL, 0);
}

int
ble_br_gap_security_initiate_conn(struct ble_br_conn *conn)
{
    struct ble_hci_lc_auth_requested_cp cmd;
    int rc;

    if (conn->sec_state.encrypted) {
        return BLE_HS_EALREADY;
    }

    if (conn->flags & BLE_BR_CONN_F_AUTH_PENDING) {
        return 0;
    }

    cmd.conn_handle = htole16(conn->handle);

    rc = ble_br_hs_cmd(BLE_HCI_OGF_LINK_CTRL, BLE_HCI_OCF_AUTH_REQUESTED, &cmd,
                       sizeof(cmd), NULL, 0);
    if (rc == 0) {
        conn->flags |= BLE_BR_CONN_F_AUTH_PENDING;
    }

    return rc;
}

static int
ble_br_gap_security_initiate_call(void *arg)
{
    struct ble_br_conn *conn;

    conn = ble_br_conn_find(*(uint16_t *)arg);
    if (conn == NULL) {
        return BLE_HS_ENOTCONN;
    }

    return ble_br_gap_security_initiate_conn(conn);
}

int
ble_br_gap_security_initiate(uint16_t conn_handle)
{
    return ble_br_hs_call(ble_br_gap_security_initiate_call, &conn_handle);
}

static int
ble_br_gap_addr_cmd(uint16_t ocf, const uint8_t *addr)
{
    struct ble_hci_lc_bd_addr_cp cmd;
    struct ble_hci_lc_bd_addr_rp rsp;

    memcpy(cmd.bd_addr, addr, BLE_DEV_ADDR_LEN);

    return ble_br_hs_cmd(BLE_HCI_OGF_LINK_CTRL, ocf, &cmd, sizeof(cmd), &rsp,
                         sizeof(rsp));
}

struct ble_br_gap_user_confirm_arg {
    const uint8_t *addr;
    bool accept;
};

static int
ble_br_gap_user_confirm_call(void *arg)
{
    struct ble_br_gap_user_confirm_arg *args = arg;

    return ble_br_gap_addr_cmd(args->accept ? BLE_HCI_OCF_USER_CONFIRM_REPLY
                                            : BLE_HCI_OCF_USER_CONFIRM_NEG_REPLY,
                               args->addr);
}

int
ble_br_gap_user_confirm(const uint8_t *addr, bool accept)
{
    struct ble_br_gap_user_confirm_arg args = {
        .addr = addr,
        .accept = accept,
    };

    return ble_br_hs_call(ble_br_gap_user_confirm_call, &args);
}

struct ble_br_gap_link_key_arg {
    const uint8_t *addr;
    const uint8_t *key;
    uint8_t key_type;
};

static int
ble_br_gap_set_link_key_call(void *arg)
{
    struct ble_br_gap_link_key_arg *args = arg;

    return ble_br_gap_link_key_store(args->addr, args->key, args->key_type);
}

int
ble_br_gap_set_link_key(const uint8_t *addr, const uint8_t *key, uint8_t key_type)
{
    struct ble_br_gap_link_key_arg args = {
        .addr = addr,
        .key = key,
        .key_type = key_type,
    };

    return ble_br_hs_call(ble_br_gap_set_link_key_call, &args);
}

static int
ble_br_gap_delete_link_key_call(void *arg)
{
    struct ble_store_key_br_link_key key;

    memset(&key, 0, sizeof(key));
    ble_br_gap_link_key_addr(&key.peer_addr, arg);

    return ble_store_delete_br_link_key(&key);
}

int
ble_br_gap_delete_link_key(const uint8_t *addr)
{
    return ble_br_hs_call(ble_br_gap_delete_link_key_call, (void *)addr);
}

static uint8_t
ble_br_gap_io_cap(void)
{
    switch (ble_hs_cfg.sm_io_cap) {
    case BLE_HS_IO_KEYBOARD_DISPLAY:
        return BLE_HCI_IO_CAP_DISPLAY_YESNO;
    default:
        /* The other values are the same on both transports */
        return ble_hs_cfg.sm_io_cap;
    }
}

static void
ble_br_gap_rx_conn_request(const struct ble_hci_ev_conn_request *ev)
{
    struct ble_hci_lc_accept_conn_req_cp accept;
    struct ble_hci_lc_reject_conn_req_cp reject;
    struct ble_br_conn *conn;
    bool crossed;
    int rc;

    if (ev->link_type != BLE_HCI_LINK_TYPE_ACL) {
#if MYNEWT_VAL(BLE_BREDR_SCO)
        ble_br_sco_rx_conn_request(ev);
#else
        memcpy(reject.bd_addr, ev->bd_addr, BLE_DEV_ADDR_LEN);
        reject.reason = BLE_ERR_CONN_REJ_RESOURCES;
        ble_br_hs_cmd(BLE_HCI_OGF_LINK_CTRL, BLE_HCI_OCF_REJECT_SYNCH_CONN_REQ,
                      &reject, sizeof(reject), NULL, 0);
#endif
        return;
    }

    /* A peer that is being paged may ask first: one connection comes of it */
    conn = ble_br_conn_find_by_addr(ev->bd_addr);
    crossed = conn != NULL;
    if (conn == NULL) {
        conn = ble_br_conn_alloc(ev->bd_addr);
    } else if (conn->flags & (BLE_BR_CONN_F_CONNECTED | BLE_BR_CONN_F_INCOMING)) {
        conn = NULL;
    }
    if (conn == NULL) {
        memcpy(reject.bd_addr, ev->bd_addr, BLE_DEV_ADDR_LEN);
        reject.reason = BLE_ERR_CONN_REJ_RESOURCES;
        ble_br_hs_cmd(BLE_HCI_OGF_LINK_CTRL, BLE_HCI_OCF_REJECT_CONN_REQ,
                      &reject, sizeof(reject), NULL, 0);
        return;
    }

    memcpy(accept.bd_addr, ev->bd_addr, BLE_DEV_ADDR_LEN);
    accept.role = BLE_HCI_ROLE_PERIPHERAL;
    rc = ble_br_hs_cmd(BLE_HCI_OGF_LINK_CTRL, BLE_HCI_OCF_ACCEPT_CONN_REQ,
                       &accept, sizeof(accept), NULL, 0);
    if (rc != 0) {
        /* The page, if there is one, goes on */
        if (!crossed) {
            ble_br_conn_free(conn);
        }
        return;
    }

    conn->flags |= BLE_BR_CONN_F_INCOMING;
    if (crossed) {
        conn->flags |= BLE_BR_CONN_F_CROSSED;
    }
}

static void
ble_br_gap_connect_event(const uint8_t *addr, uint16_t conn_handle, int status)
{
    struct ble_br_gap_event event;

    memset(&event, 0, sizeof(event));
    event.type = BLE_BR_GAP_EVENT_CONNECT;
    event.connect.status = status;
    event.connect.conn_handle = conn_handle;
    memcpy(event.connect.addr, addr, BLE_DEV_ADDR_LEN);

    ble_br_gap_event(&event);
}

void
ble_br_gap_conn_failed(struct ble_br_conn *conn, int status)
{
    uint8_t addr[BLE_DEV_ADDR_LEN];

    memcpy(addr, conn->addr, BLE_DEV_ADDR_LEN);
    ble_br_conn_free(conn);

    ble_br_gap_connect_event(addr, BLE_HS_CONN_HANDLE_NONE, status);
}

static void
ble_br_gap_rx_conn_cmp(const struct ble_hci_ev_conn_done *ev)
{
    struct ble_br_conn *conn;

    conn = ble_br_conn_find_by_addr(ev->bd_addr);
    if (conn == NULL) {
        /* Nothing would ever end a connection the host has no record of */
        if (ev->status == 0 && ev->link_type == BLE_HCI_LINK_TYPE_ACL) {
            ble_br_gap_disconnect(le16toh(ev->conn_handle),
                                  BLE_ERR_REM_USER_CONN_TERM);
        }
        return;
    }

    if (conn->flags & BLE_BR_CONN_F_CONNECTED) {
        return;
    }

    if (ev->status != 0) {
        /* The page of a peer that asked meanwhile ends like this, and the
         * connection it was let have is still to come
         */
        if ((conn->flags & BLE_BR_CONN_F_CROSSED) &&
            (ev->status == BLE_ERR_PAGE_TMO ||
             ev->status == BLE_ERR_ACL_CONN_EXISTS)) {
            conn->flags &= ~BLE_BR_CONN_F_CROSSED;
            return;
        }

        ble_br_gap_conn_failed(conn, BLE_HS_HCI_ERR(ev->status));
        return;
    }

    conn->handle = le16toh(ev->conn_handle);
    conn->flags |= BLE_BR_CONN_F_CONNECTED;
    conn->flags &= ~BLE_BR_CONN_F_CROSSED;

    ble_br_gap_connect_event(conn->addr, conn->handle, 0);
}

void
ble_br_gap_rx_disconn_cmp(struct ble_br_conn *conn, uint8_t reason)
{
    struct ble_br_gap_event event;

    memset(&event, 0, sizeof(event));
    event.type = BLE_BR_GAP_EVENT_DISCONNECT;
    event.disconnect.conn_handle = conn->handle;
    event.disconnect.reason = BLE_HS_HCI_ERR(reason);
    memcpy(event.disconnect.addr, conn->addr, BLE_DEV_ADDR_LEN);

    conn->flags &= ~BLE_BR_CONN_F_CONNECTED;

    /* The audio first: its end is told while its profile is still up */
#if MYNEWT_VAL(BLE_BREDR_SCO)
    ble_br_sco_conn_broken(conn->addr);
#endif
    ble_br_sdp_conn_broken(conn->handle);
    ble_br_l2cap_conn_broken(conn);
#if MYNEWT_VAL(BLE_BREDR_HFP_HF)
    ble_br_hfp_hf_conn_broken(event.disconnect.conn_handle);
#endif
#if MYNEWT_VAL(BLE_BREDR_PBAP_PCE)
    ble_br_pbap_pce_conn_broken(event.disconnect.conn_handle);
#endif
    ble_br_conn_free(conn);

    ble_br_gap_event(&event);
}

/*
 * Whether the encryption that was turned on is one the host takes: with a key
 * of the minimum size, which it reads as the controller is free to agree on a
 * shorter one, and got in a pairing of the level the build asks for. The
 * highest level also takes the encryption of Secure Connections.
 */
static int
ble_br_gap_sec_check(struct ble_br_conn *conn, uint8_t mode)
{
    struct ble_hci_rd_enc_key_size_cp cmd;
    struct ble_hci_rd_enc_key_size_rp rsp;
    bool authenticated;
    int rc;

    cmd.conn_handle = htole16(conn->handle);
    rc = ble_br_hs_cmd(BLE_HCI_OGF_STATUS_PARAMS, BLE_HCI_OCF_RD_ENC_KEY_SIZE,
                       &cmd, sizeof(cmd), &rsp, sizeof(rsp));
    if (rc != 0) {
        return rc;
    }
    if (le16toh(rsp.conn_handle) != conn->handle || rsp.key_size > 16) {
        return BLE_HS_ECONTROLLER;
    }
    if (rsp.key_size < MYNEWT_VAL(BLE_BREDR_MIN_ENC_KEY_SIZE)) {
        return BLE_HS_EENCRYPT_KEY_SZ;
    }

    if (conn->key_type == BLE_BR_CONN_KEY_TYPE_NONE ||
        conn->key_type == BLE_HCI_LINK_KEY_TYPE_DEBUG) {
        return BLE_HS_EAUTHEN;
    }

    authenticated = ble_br_gap_key_type_authenticated(conn->key_type);
    if (MYNEWT_VAL(BLE_SM_LVL) >= 3 && !authenticated) {
        return BLE_HS_EAUTHEN;
    }
    if (MYNEWT_VAL(BLE_SM_LVL) >= 4 &&
        (conn->key_type != BLE_HCI_LINK_KEY_TYPE_AUTH_P256 ||
         mode != BLE_HCI_ENCRYPT_AES_CCM)) {
        return BLE_HS_EAUTHEN;
    }

    conn->sec_state.encrypted = 1;
    conn->sec_state.authenticated = authenticated;
    conn->sec_state.bonded = (conn->flags & BLE_BR_CONN_F_KEY_STORED) != 0;
    conn->sec_state.key_size = rsp.key_size;

    return 0;
}

void
ble_br_gap_rx_enc_change(struct ble_br_conn *conn, uint8_t status, uint8_t mode)
{
    struct ble_br_gap_event event;
    int rc;

    conn->flags &= ~BLE_BR_CONN_F_AUTH_PENDING;

    rc = status == 0 ? 0 : BLE_HS_HCI_ERR(status);
    if (rc == 0) {
        memset(&conn->sec_state, 0, sizeof(conn->sec_state));
        if (mode != 0) {
            rc = ble_br_gap_sec_check(conn, mode);
        }
        if (rc != 0) {
            /* Encryption the host does not take is no better than none */
            ble_br_gap_terminate_conn(conn, BLE_ERR_AUTH_FAIL);
        }
    }

    memset(&event, 0, sizeof(event));
    event.type = BLE_BR_GAP_EVENT_ENC_CHANGE;
    event.enc_change.status = rc;
    event.enc_change.conn_handle = conn->handle;
    event.enc_change.encrypted = conn->sec_state.encrypted;
    event.enc_change.secure_connections =
        conn->sec_state.encrypted && mode == BLE_HCI_ENCRYPT_AES_CCM;
    event.enc_change.sec_state = conn->sec_state;

    ble_br_l2cap_enc_change(conn);
#if MYNEWT_VAL(BLE_BREDR_HFP_HF)
    ble_br_hfp_hf_enc_change(conn->handle, event.enc_change.status);
#endif
#if MYNEWT_VAL(BLE_BREDR_PBAP_PCE)
    ble_br_pbap_pce_enc_change(conn->handle, event.enc_change.status);
#endif

    ble_br_gap_event(&event);
}

static void
ble_br_gap_rx_mode_change(const struct ble_hci_ev_mode_change *ev)
{
    struct ble_br_gap_event event;

    if (ble_br_conn_find(le16toh(ev->conn_handle)) == NULL) {
        return;
    }

    memset(&event, 0, sizeof(event));
    event.type = BLE_BR_GAP_EVENT_MODE_CHANGE;
    event.mode_change.status = ev->status == 0 ? 0 : BLE_HS_HCI_ERR(ev->status);
    event.mode_change.conn_handle = le16toh(ev->conn_handle);
    event.mode_change.sniff = ev->mode == BLE_HCI_MODE_SNIFF;
    event.mode_change.interval = le16toh(ev->interval);

    ble_br_gap_event(&event);
}

static void
ble_br_gap_rx_auth_cmp(const struct ble_hci_ev_auth_cmp *ev)
{
    struct ble_br_conn *conn;
    uint8_t status;

    conn = ble_br_conn_find(le16toh(ev->conn_handle));
    if (conn == NULL) {
        return;
    }

    /* A key the peer says it misses is kept: whoever answers as the peer
     * could say so, and forgetting a peer is up to the application
     */
    status = ev->status;
    if (status == 0) {
        if (conn->sec_state.encrypted) {
            conn->flags &= ~BLE_BR_CONN_F_AUTH_PENDING;
            return;
        }
        /* The procedure goes on until the link is encrypted */
        if (ble_br_gap_set_encrypt(conn) == 0) {
            return;
        }
        status = BLE_ERR_UNSPECIFIED;
    }

    ble_br_gap_rx_enc_change(conn, status, 0);
}

static void
ble_br_gap_rx_link_key_req(const struct ble_hci_ev_bd_addr *ev)
{
    struct ble_hci_lc_link_key_req_reply_cp cmd;
    struct ble_hci_lc_bd_addr_rp rsp;
    struct ble_store_value_br_link_key value;
    struct ble_br_conn *conn;

    conn = ble_br_conn_find_by_addr(ev->bd_addr);
    if (conn == NULL || ble_br_gap_link_key_find(ev->bd_addr, &value) != 0) {
        ble_br_gap_addr_cmd(BLE_HCI_OCF_LINK_KEY_REQ_NEG_REPLY, ev->bd_addr);
        return;
    }

    conn->key_type = value.key_type;
    conn->flags |= BLE_BR_CONN_F_KEY_STORED;

    memcpy(cmd.bd_addr, ev->bd_addr, BLE_DEV_ADDR_LEN);
    memcpy(cmd.key, value.key, sizeof(cmd.key));
    ble_br_hs_cmd(BLE_HCI_OGF_LINK_CTRL, BLE_HCI_OCF_LINK_KEY_REQ_REPLY, &cmd,
                  sizeof(cmd), &rsp, sizeof(rsp));
}

static void
ble_br_gap_rx_link_key_notify(const struct ble_hci_ev_link_key_notify *ev)
{
    static const uint8_t null_key[BLE_BR_GAP_LINK_KEY_LEN];
    struct ble_br_conn *conn;
    uint8_t key_type;

    conn = ble_br_conn_find_by_addr(ev->bd_addr);
    if (conn == NULL) {
        return;
    }

    /* A changed key is of the type of the one it takes the place of */
    key_type = ev->key_type;
    if (key_type == BLE_HCI_LINK_KEY_TYPE_CHANGED) {
        key_type = conn->key_type;
    }

    conn->flags &= ~BLE_BR_CONN_F_KEY_STORED;

    /* Not a key of a pairing that can be told from anyone else's, or one
     * that would take the place of a better one: the link is not trusted
     */
    if (key_type == BLE_BR_CONN_KEY_TYPE_NONE ||
        key_type == BLE_HCI_LINK_KEY_TYPE_DEBUG ||
        memcmp(ev->key, null_key, sizeof(null_key)) == 0 ||
        ble_br_gap_link_key_weaker(ev->bd_addr, key_type)) {
        conn->key_type = BLE_BR_CONN_KEY_TYPE_NONE;
        if (conn->flags & BLE_BR_CONN_F_CONNECTED) {
            ble_br_gap_terminate_conn(conn, BLE_ERR_AUTH_FAIL);
        }
        return;
    }

    conn->key_type = key_type;

    /* Kept past this connection if both sides bond */
    if (!ble_hs_cfg.sm_bonding ||
        (conn->peer_auth_req & ~BLE_HCI_AUTH_REQ_MITM) == BLE_HCI_AUTH_REQ_NO_BONDING) {
        return;
    }

    if (ble_br_gap_link_key_store(ev->bd_addr, ev->key, key_type) != 0) {
        return;
    }
    conn->flags |= BLE_BR_CONN_F_KEY_STORED;

    ble_br_gap_link_key_event(ev->bd_addr, ev->key, key_type);
}

static void
ble_br_gap_rx_io_cap_req(const struct ble_hci_ev_bd_addr *ev)
{
    struct ble_hci_lc_io_cap_req_neg_reply_cp neg;
    struct ble_hci_lc_io_cap_req_reply_cp cmd;
    struct ble_hci_lc_bd_addr_rp rsp;

    if (!ble_br_gap_pairable || MYNEWT_VAL(BLE_SM_LVL) == 1) {
        memcpy(neg.bd_addr, ev->bd_addr, BLE_DEV_ADDR_LEN);
        neg.reason = BLE_ERR_NO_PAIRING;
        ble_br_hs_cmd(BLE_HCI_OGF_LINK_CTRL, BLE_HCI_OCF_IO_CAP_REQ_NEG_REPLY,
                      &neg, sizeof(neg), &rsp, sizeof(rsp));
        return;
    }

    memcpy(cmd.bd_addr, ev->bd_addr, BLE_DEV_ADDR_LEN);
    cmd.io_cap = ble_br_gap_io_cap();
    cmd.oob_present = 0;
    cmd.auth_req = ble_hs_cfg.sm_bonding ? BLE_HCI_AUTH_REQ_GENERAL_BONDING
                                         : BLE_HCI_AUTH_REQ_NO_BONDING;
    if (ble_hs_cfg.sm_mitm && cmd.io_cap != BLE_HCI_IO_CAP_NO_INPUT_OUTPUT) {
        cmd.auth_req |= BLE_HCI_AUTH_REQ_MITM;
    }

    ble_br_hs_cmd(BLE_HCI_OGF_LINK_CTRL, BLE_HCI_OCF_IO_CAP_REQ_REPLY, &cmd,
                  sizeof(cmd), &rsp, sizeof(rsp));
}

static void
ble_br_gap_rx_io_cap_rsp(const struct ble_hci_ev_io_cap_rsp *ev)
{
    struct ble_br_conn *conn;

    conn = ble_br_conn_find_by_addr(ev->bd_addr);
    if (conn != NULL) {
        conn->peer_auth_req = ev->auth_req;
    }
}

static void
ble_br_gap_rx_user_confirm_req(const struct ble_hci_ev_user_confirm_req *ev)
{
    struct ble_br_gap_event event;

    /* Nothing to compare the value with: the pairing is not authenticated */
    if (ble_br_gap_io_cap() == BLE_HCI_IO_CAP_NO_INPUT_OUTPUT) {
        ble_br_gap_addr_cmd(BLE_HCI_OCF_USER_CONFIRM_REPLY, ev->bd_addr);
        return;
    }

    /* Nobody to compare it */
    if (ble_br_gap_cb == NULL) {
        ble_br_gap_addr_cmd(BLE_HCI_OCF_USER_CONFIRM_NEG_REPLY, ev->bd_addr);
        return;
    }

    memset(&event, 0, sizeof(event));
    event.type = BLE_BR_GAP_EVENT_USER_CONFIRM;
    memcpy(event.user_confirm.addr, ev->bd_addr, BLE_DEV_ADDR_LEN);
    event.user_confirm.numeric_value = le32toh(ev->numeric_value);

    ble_br_gap_event(&event);
}

static void
ble_br_gap_rx_simple_pair_cmp(const struct ble_hci_ev_simple_pair_comp *ev)
{
    struct ble_br_gap_event event;

    memset(&event, 0, sizeof(event));
    event.type = BLE_BR_GAP_EVENT_PAIRING_COMPLETE;
    event.pairing_complete.status = ev->status == 0 ? 0 : BLE_HS_HCI_ERR(ev->status);
    memcpy(event.pairing_complete.addr, ev->bd_addr, BLE_DEV_ADDR_LEN);

    ble_br_gap_event(&event);
}

int
ble_br_gap_rx_evt(uint8_t code, const void *data, unsigned int len)
{
    switch (code) {
    case BLE_HCI_EVCODE_CONN_REQUEST:
        if (len != sizeof(struct ble_hci_ev_conn_request)) {
            return BLE_HS_ECONTROLLER;
        }
        ble_br_gap_rx_conn_request(data);
        return 0;

    case BLE_HCI_EVCODE_CONN_DONE:
        if (len != sizeof(struct ble_hci_ev_conn_done)) {
            return BLE_HS_ECONTROLLER;
        }
        ble_br_gap_rx_conn_cmp(data);
        return 0;

    case BLE_HCI_EVCODE_AUTH_CMP:
        if (len != sizeof(struct ble_hci_ev_auth_cmp)) {
            return BLE_HS_ECONTROLLER;
        }
        ble_br_gap_rx_auth_cmp(data);
        return 0;

    case BLE_HCI_EVCODE_MODE_CHANGE:
        if (len != sizeof(struct ble_hci_ev_mode_change)) {
            return BLE_HS_ECONTROLLER;
        }
        ble_br_gap_rx_mode_change(data);
        return 0;

    case BLE_HCI_EVCODE_LINK_KEY_REQ:
        if (len != sizeof(struct ble_hci_ev_bd_addr)) {
            return BLE_HS_ECONTROLLER;
        }
        ble_br_gap_rx_link_key_req(data);
        return 0;

    case BLE_HCI_EVCODE_LINK_KEY_NOTIFY:
        if (len != sizeof(struct ble_hci_ev_link_key_notify)) {
            return BLE_HS_ECONTROLLER;
        }
        ble_br_gap_rx_link_key_notify(data);
        return 0;

    case BLE_HCI_EVCODE_PIN_CODE_REQ:
        if (len != sizeof(struct ble_hci_ev_bd_addr)) {
            return BLE_HS_ECONTROLLER;
        }
        /* Legacy pairing is not supported */
        ble_br_gap_addr_cmd(BLE_HCI_OCF_PIN_CODE_REQ_NEG_REPLY,
                            ((const struct ble_hci_ev_bd_addr *)data)->bd_addr);
        return 0;

    case BLE_HCI_EVOCDE_IO_CAP_REQ:
        if (len != sizeof(struct ble_hci_ev_bd_addr)) {
            return BLE_HS_ECONTROLLER;
        }
        ble_br_gap_rx_io_cap_req(data);
        return 0;

    case BLE_HCI_EVCODE_IO_CAP_RSP:
        if (len != sizeof(struct ble_hci_ev_io_cap_rsp)) {
            return BLE_HS_ECONTROLLER;
        }
        ble_br_gap_rx_io_cap_rsp(data);
        return 0;

    case BLE_HCI_EVCODE_PASSKEY_REQ:
        if (len != sizeof(struct ble_hci_ev_bd_addr)) {
            return BLE_HS_ECONTROLLER;
        }
        /* A passkey can be neither entered nor shown */
        ble_br_gap_addr_cmd(BLE_HCI_OCF_PASSKEY_REQ_NEG_REPLY,
                            ((const struct ble_hci_ev_bd_addr *)data)->bd_addr);
        return 0;

    case BLE_HCI_EVCODE_USER_CONFIRM_REQ:
        if (len != sizeof(struct ble_hci_ev_user_confirm_req)) {
            return BLE_HS_ECONTROLLER;
        }
        ble_br_gap_rx_user_confirm_req(data);
        return 0;

    case BLE_HCI_EVCODE_SIMPLE_PAIR_COMP:
        if (len != sizeof(struct ble_hci_ev_simple_pair_comp)) {
            return BLE_HS_ECONTROLLER;
        }
        ble_br_gap_rx_simple_pair_cmp(data);
        return 0;

    default:
        return BLE_HS_ENOTSUP;
    }
}

#endif
