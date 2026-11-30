/* SPDX-FileCopyrightText: 2026 The SCOURGE Project contributors
 * SPDX-License-Identifier: AGPL-3.0-only
 *
 * aa_bootstrap — wireless Android Auto's Bluetooth bootstrap, inside vbtd.
 *
 * WHY THIS EXISTS
 * ---------------
 * Wireless AA starts on Bluetooth: the phone asks SDP for the record carrying
 * 4DE17A00-52CB-11E6-BDF4-0800200C9A66, reads the RFCOMM channel out of its
 * protocol descriptor list, dials that channel and then exchanges three tiny
 * WPP messages with us (start request / info response / connect status).  Only
 * after that does it join the 5 GHz AP and open TLS.
 *
 * This unit has no kernel Bluetooth stack: vbtd IS the stack, running in
 * userspace on /dev/ttyS0 (docs/22 section 5b).  So the record has to be
 * published inside the vendor stack's own SDP database and the RFCOMM server
 * has to live inside the vendor's own RFCOMM multiplexer, reachable through the
 * symbols vbtd exports.  That is what this file does, and it is the only reason
 * it is an LD_PRELOAD shim rather than a daemon of its own.
 *
 * SAFETY MODEL
 * ------------
 *   - Dormant unless AA_BOOTSTRAP_RUN=1 in the environment.  No marker, no
 *     constructor work at all: the shim can be installed and left alone.
 *   - If any required symbol is missing, it logs and refuses.  It never guesses.
 *   - It never logs or writes the AP key.  The key goes only into the WPP reply
 *     that the phone asked for.
 *   - The vendor stack keeps ownership: we register a record and a server, we
 *     never replace vbtd's own profiles.
 *
 * The protocol work is not re-implemented here: RFCOMM framing and the WPP
 * state machine are packages/aa/src/aa_rfcomm.c and aa_btboot.c, host-tested.
 * This file is the seam between those and the vendor API.
 */
#define _GNU_SOURCE
#include <dlfcn.h>
#include <fcntl.h>
#include <limits.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

#include "vbtd_abi.h"

#include "../../packages/aa/src/aa_ap.h"
#include "../../packages/aa/src/aa_sdp.h"
#include "../../packages/aa/src/aa_btboot.h"
#include "../../packages/aa/src/aa_rfcomm.h"

#define AA_BOOTSTRAP_MARKER "AA_BOOTSTRAP_RUN"
#define AA_BOOTSTRAP_LOG_ENV "AA_BOOTSTRAP_LOG"
#define AA_BOOTSTRAP_ENDPOINT_ENV "AA_BOOTSTRAP_ENDPOINT"
#define AA_BOOTSTRAP_CHANNEL 8u
#define AA_BOOTSTRAP_SERVICE_UUID 0x1101u
#define AA_BOOTSTRAP_MTU 0x280u

/* One context: the vendor hands this back in every callback, so the bridge does
 * not need globals that could be wrong if vbtd ever opens a second server. */
typedef struct {
    aa_vbtd_api api;
    aa_vbtd_bd_addr local_addr;
    uint16_t port_handle;
    bool have_port;
    aa_btboot boot;
    aa_ap_endpoint endpoint;
    bool started;
    uint32_t data_in;
    uint32_t data_out;
    uint32_t events;
} aa_bootstrap_ctx;

static aa_bootstrap_ctx g_ctx;
static int g_log_fd = -1;
static bool g_armed;

#include <errno.h>

/* Local decimal parser: atoi() compiled against a newer host glibc redirects to
 * __isoc23_strtol, which the unit's glibc 2.25 does not export.  The shim is
 * built with host headers and linked against the target libc, so it must not
 * depend on that redirect. */
static unsigned parse_uint(const char *text)
{
    unsigned value = 0u;
    if (text == NULL)
        return 0u;
    while (*text >= '0' && *text <= '9') {
        if (value > (UINT_MAX - (unsigned)(*text - '0')) / 10u)
            return value;
        value = value * 10u + (unsigned)(*text - '0');
        text++;
    }
    return value;
}

static void bs_log(const char *fmt, ...)
{
    if (g_log_fd < 0) {
        const char *path = getenv(AA_BOOTSTRAP_LOG_ENV);
        g_log_fd = path && *path ? open(path, O_WRONLY | O_CREAT | O_APPEND, 0600) : -2;
        if (g_log_fd < 0) return;
    }
    char line[512];
    va_list ap;
    va_start(ap, fmt);
    int n = vsnprintf(line, sizeof line, fmt, ap);
    va_end(ap);
    if (n <= 0) return;
    if ((size_t)n >= sizeof line) n = (int)sizeof line - 1;
    (void)!write(g_log_fd, line, (size_t)n);
    (void)!write(g_log_fd, "\n", 1);
}

/* The endpoint (SSID / key / BSSID / address / port) comes from the WiFi daemon:
 * it owns the AP, so it is the only correct source.  The file is written by
 * wifi_daemon as shell-style key=value, one per line, mode 0600. */
static bool load_endpoint(aa_ap_endpoint *endpoint)
{
    const char *path = getenv(AA_BOOTSTRAP_ENDPOINT_ENV);
    if (!path || !*path) {
        bs_log("endpoint: no %s given; the bootstrap cannot announce an AP", AA_BOOTSTRAP_ENDPOINT_ENV);
        return false;
    }
    FILE *f = fopen(path, "r");
    if (!f) {
        bs_log("endpoint: cannot read %s", path);
        return false;
    }
    char ssid[AA_BTBOOT_MAX_SSID + 1u] = "", key[AA_BTBOOT_MAX_KEY + 1u] = "";
    char bssid[AA_BTBOOT_BSSID_LEN + 1u] = "", addr[AA_AP_MAX_ADDRESS + 1u] = "";
    unsigned port = 0;
    char line[512];
    while (fgets(line, sizeof line, f)) {
        char *eq = strchr(line, '=');
        if (!eq) continue;
        *eq++ = 0;
        char *value = eq;
        char *nl = strpbrk(value, "\r\n");
        if (nl) *nl = 0;
        if (!strcmp(line, "ssid")) {
            snprintf(ssid, sizeof ssid, "%s", value);
        } else if (!strcmp(line, "key")) {
            snprintf(key, sizeof key, "%s", value);
        } else if (!strcmp(line, "bssid")) {
            snprintf(bssid, sizeof bssid, "%s", value);
        } else if (!strcmp(line, "address")) {
            snprintf(addr, sizeof addr, "%s", value);
        } else if (!strcmp(line, "port")) {
            port = parse_uint(value);
        }
    }
    fclose(f);
    /* The key is never echoed, not even its length in clear text beyond what the
     * WPP encoder itself needs. */
    bs_log("endpoint: loaded ssid=%s bssid=%s address=%s port=%u",
           ssid[0] ? ssid : "(empty)", bssid[0] ? bssid : "(empty)",
           addr[0] ? addr : "(empty)", port);
    if (!ssid[0] || !key[0] || !bssid[0] || !addr[0] || port == 0) {
        bs_log("endpoint: incomplete; the bootstrap is not started");
        return false;
    }
    snprintf(endpoint->ssid, sizeof endpoint->ssid, "%s", ssid);
    snprintf(endpoint->key, sizeof endpoint->key, "%s", key);
    snprintf(endpoint->bssid, sizeof endpoint->bssid, "%s", bssid);
    snprintf(endpoint->address, sizeof endpoint->address, "%s", addr);
    endpoint->port = (uint16_t)port;
    /* Do not keep a second copy of the key inside this process longer than the
     * handshake needs it - the stack copy above is the one the encoder reads. */
    memset(key, 0, sizeof key);
    return true;
}

/* Publish the AA record.  The phone finds us by the UUID alone, so that attribute
 * is the one that must be right; the protocol list is what tells it channel 8. */
static bool register_sdp(aa_bootstrap_ctx *ctx)
{
    static const uint8_t aa_uuid[16] = {
        0x4Du, 0xE1u, 0x7Au, 0x00u, 0x52u, 0xCBu, 0x11u, 0xE6u,
        0xBDu, 0xF4u, 0x08u, 0x00u, 0x20u, 0x0Cu, 0x9Au, 0x66u
    };
    bs_log("sdp: creating record");
    uint32_t handle = ctx->api.sdp_create_record ? ctx->api.sdp_create_record() : 0u;
    bs_log("sdp: record handle %u", handle);
    if (handle == 0u) {
        bs_log("sdp: CreateRecord returned 0; no record published");
        return false;
    }
    /* SDP_AddServiceClassIdList on this vendor stack takes a list of 16-bit
     * UUIDs (the disassembly loops over uint16 entries), so a 128-bit AA UUID
     * cannot go through it.  Publish the UUID as a normal attribute: a sequence
     * containing one UUID-128 data element. */
    uint8_t class_list[19] = {0x35u, 0x11u, 0x1Cu};
    memcpy(class_list + 3u, aa_uuid, 16u);
    bs_log("sdp: adding service class list");
    if (!ctx->api.sdp_add_attribute ||
        !ctx->api.sdp_add_attribute(handle, AA_VBTD_ATTR_SERVICE_CLASS_ID_LIST,
                                   AA_VBTD_SDP_TYPE_SEQ,
                                   (uint16_t)sizeof class_list, class_list)) {
        bs_log("sdp: AddAttribute(service class list) failed for handle %u", handle);
        return false;
    }
    /* ProtocolDescriptorList: [L2CAP psm 3][RFCOMM channel 8].  Built as the
     * vendor's own encoders take it: a length-prefixed descriptor blob. */
    uint8_t proto[16];
    size_t at = 0u;
    proto[at++] = 0x35u;            /* sequence, 1-byte length */
    proto[at++] = 0x0Cu;            /* 12 bytes follow */
    proto[at++] = 0x35u;            /* nested: L2CAP */
    proto[at++] = 0x03u;
    proto[at++] = 0x19u;            /* UUID16 */
    proto[at++] = 0x01u;
    proto[at++] = 0x00u;            /* 0x0100 = L2CAP */
    proto[at++] = 0x09u;            /* uint16 */
    proto[at++] = 0x00u;
    proto[at++] = (uint8_t)AA_SDP_L2CAP_PSM_RFCOMM;
    proto[at++] = 0x35u;            /* nested: RFCOMM */
    proto[at++] = 0x03u;
    proto[at++] = 0x19u;            /* UUID16 */
    proto[at++] = 0x00u;
    proto[at++] = 0x03u;            /* 0x0003 = RFCOMM */
    proto[at++] = (uint8_t)AA_BOOTSTRAP_CHANNEL;
    bs_log("sdp: adding protocol list");
    /* The vendor AddProtocolList wants its own protocol-list encoding and
     * crashed with the sequence we built.  AddAttribute takes the raw SDP data
     * element, so use the low-level writer for both attributes. */
    if (ctx->api.sdp_add_attribute &&
        ctx->api.sdp_add_attribute(handle, AA_VBTD_ATTR_PROTOCOL_DESCRIPTOR_LIST,
                                   AA_VBTD_SDP_TYPE_SEQ, (uint16_t)at, proto)) {
        bs_log("sdp: protocol list published (L2CAP psm 3, RFCOMM %u)", AA_BOOTSTRAP_CHANNEL);
        return true;
    }
    bs_log("sdp: protocol list could not be published");
    return false;
}

/* Send one WPP payload to the phone.
 *
 * The vendor stack owns RFCOMM: it runs the multiplexer, negotiates the DLCI and
 * raises OPEN when the channel is usable.  What travels through PORT_WriteData is
 * therefore the WPP payload itself, not a GSM 07.10 frame - aa_rfcomm exists for
 * the case where we have to be the multiplexer ourselves, which is not this one.
 * Encoding it here would double-frame every message. */
static void send_to_phone(aa_bootstrap_ctx *ctx, const uint8_t *payload, size_t len)
{
    if (!ctx->have_port || !payload || len == 0u) return;
    if (!ctx->api.port_write_data) {
        bs_log("wpp: no PORT_WriteData; cannot answer the phone");
        return;
    }
    int32_t wrote = ctx->api.port_write_data(ctx->port_handle, payload, (uint16_t)len);
    if (wrote > 0) {
        ctx->data_out++;
        bs_log("wpp: wrote %zu bytes to the phone", len);
    } else {
        bs_log("wpp: port_write_data returned %d", wrote);
    }
}

/* Hand whatever the phone sent to the WPP state machine.  The vendor stack has
 * already deframed it: these are WPP messages, back to back.  Replies go out
 * through send_to_phone(). */
static void handle_phone_bytes(aa_bootstrap_ctx *ctx, const uint8_t *data, size_t len)
{
    ctx->data_in++;
    const uint8_t *app_data = data;
    size_t app_len = len;

    size_t at = 0u;
    while (at < app_len) {
        uint16_t message_id = 0u;
        const uint8_t *body = NULL;
        size_t body_len = 0u, consumed = 0u;
        if (aa_btboot_unpack(app_data + at, app_len - at, ctx->boot.length_includes_message_id,
                             &message_id, &body, &body_len, &consumed) != AA_BTBOOT_OK) {
            bs_log("wpp: unpack failed at %zu of %zu", at, app_len);
            return;
        }
        uint8_t out[AA_BTBOOT_MAX_PACKET];
        size_t out_len = 0u;
        aa_btboot_status status =
            aa_btboot_on_packet(&ctx->boot, message_id, body, body_len, out, sizeof out, &out_len);
        bs_log("wpp: message %u -> %s, state %s", (unsigned)message_id,
               aa_btboot_status_name(status), aa_btboot_state_name(ctx->boot.state));
        if (status != AA_BTBOOT_OK && status != AA_BTBOOT_ERR_STATE)
            return;
        if (out_len) send_to_phone(ctx, out, out_len);
        at += consumed;
    }
}

/* The vendor callback.  Every event vbtd raises for our server lands here. */
static void on_rfcomm_event(uint16_t event, uint16_t port_handle, void *context)
{
    aa_bootstrap_ctx *ctx = context ? (aa_bootstrap_ctx *)context : &g_ctx;
    ctx->events++;
    bs_log("rfcomm: event %u (%s) port=%u", (unsigned)event, aa_vbtd_event_name(event),
           (unsigned)port_handle);
    switch (event) {
    case AA_VBTD_RFCOMM_OPEN_EVT: {
        ctx->port_handle = port_handle;
        ctx->have_port = true;
        if (!ctx->started) {
            aa_btboot_start start;
            memset(&start, 0, sizeof start);
            snprintf(start.ip, sizeof start.ip, "%s", ctx->endpoint.address);
            start.port = ctx->endpoint.port;
            uint8_t packet[AA_BTBOOT_MAX_PACKET];
            size_t packet_len = 0u;
            if (aa_btboot_begin(&ctx->boot, &start, packet, sizeof packet, &packet_len) ==
                AA_BTBOOT_OK) {
                ctx->started = true;
                /* The start request goes out unframed: at this point the phone has
                 * just opened the DLCI and the multiplexer is up, so the first WPP
                 * message is the one that establishes the data channel. */
                if (ctx->api.port_write_data) {
                    (void)ctx->api.port_write_data(ctx->port_handle, packet, (uint16_t)packet_len);
                    ctx->data_out++;
                    bs_log("wpp: sent start request (%zu bytes)", packet_len);
                }
            } else {
                bs_log("wpp: begin failed; credentials or framing refused");
            }
        }
        /* A second route to the payload: some vendor builds deliver data through
         * a port callback rather than the RFCOMM event.  Attaching it is harmless
         * when the RFCOMM path is the one that fires. */
        if (ctx->api.port_set_data_callback) {
            (void)ctx->api.port_set_data_callback(port_handle, NULL, ctx);
        }
        break;
    }
    case AA_VBTD_RFCOMM_DATA_EVT: {
        if (ctx->api.port_read_data) {
            uint8_t buf[AA_RFCOMM_BUFFER];
            int32_t got = ctx->api.port_read_data(port_handle, buf, (uint16_t)sizeof buf);
            if (got > 0) handle_phone_bytes(ctx, buf, (size_t)got);
        }
        break;
    }
    case AA_VBTD_RFCOMM_CLOSE_EVT:
    case AA_VBTD_RFCOMM_ERROR_EVT:
        ctx->have_port = false;
        ctx->started = false;
        break;
    default:
        break;
    }
}

/* Resolve one symbol, logging its absence by name. */
static void *need(const char *name)
{
    void *p = dlsym(RTLD_DEFAULT, name);
    if (!p) bs_log("symbol missing: %s", name);
    return p;
}

bool aa_vbtd_resolve(aa_vbtd_api *api)
{
    if (!api) return false;
    memset(api, 0, sizeof *api);
    api->sdp_create_record = need("SDP_CreateRecord");
    api->sdp_add_service_class_id_list = need("SDP_AddServiceClassIdList");
    api->sdp_add_attribute = need("SDP_AddAttribute");
    api->sdp_add_protocol_list = need("SDP_AddProtocolList");
    api->sdp_add_profile_descriptor_list = need("SDP_AddProfileDescriptorList");
    api->rfcomm_create_connection = need("RFCOMM_CreateConnection");
    api->rfcomm_remove_connection = need("RFCOMM_RemoveConnection");
    api->rfcomm_remove_server = need("RFCOMM_RemoveServer");
    api->port_set_data_callback = need("PORT_SetDataCallback");
    api->port_read_data = need("PORT_ReadData");
    api->port_write_data = need("PORT_WriteData");
    /* Only these three are hard requirements: without them there is no record and
     * no server, so starting would only produce a half-registered stack. */
    return api->sdp_create_record && api->rfcomm_create_connection;
}

const char *aa_vbtd_event_name(uint16_t event)
{
    switch (event) {
    case AA_VBTD_RFCOMM_OPEN_EVT: return "open";
    case AA_VBTD_RFCOMM_CLOSE_EVT: return "close";
    case AA_VBTD_RFCOMM_DATA_EVT: return "data";
    case AA_VBTD_RFCOMM_FLOW_EVT: return "flow";
    case AA_VBTD_RFCOMM_CONG_EVT: return "congestion";
    case AA_VBTD_RFCOMM_ERROR_EVT: return "error";
    default: return "unknown";
    }
}

/* Called by the fake (host test) explicitly, and by the constructor in vbtd. */
bool aa_bootstrap_start(aa_vbtd_api *provided)
{
    aa_bootstrap_ctx *ctx = &g_ctx;
    memset(ctx, 0, sizeof *ctx);
    if (provided) {
        ctx->api = *provided;
    } else if (!aa_vbtd_resolve(&ctx->api)) {
        bs_log("refusing: the vendor SDP/RFCOMM symbols are not resolvable here");
        return false;
    }
    if (!load_endpoint(&ctx->endpoint)) return false;

    aa_btboot_reset(&ctx->boot);
    aa_btboot_info info;
    memset(&info, 0, sizeof info);
    if (aa_ap_btboot_info(&ctx->endpoint, &info) != AA_AP_OK) {
        bs_log("refusing: the AP endpoint does not form a valid WPP announcement");
        return false;
    }
    if (aa_btboot_set_credentials(&ctx->boot, &info) != AA_BTBOOT_OK) {
        bs_log("refusing: WPP credentials rejected");
        return false;
    }
    memset(&info, 0, sizeof info);

    if (!register_sdp(ctx)) return false;

    uint16_t handle = 0u;
    if (!ctx->api.rfcomm_create_connection) {
        bs_log("refusing: RFCOMM_CreateConnection is not resolvable");
        return false;
    }
    bs_log("rfcomm: creating channel %u", AA_BOOTSTRAP_CHANNEL);
    uint16_t rc = ctx->api.rfcomm_create_connection(AA_BOOTSTRAP_SERVICE_UUID,
                                                    (uint8_t)AA_BOOTSTRAP_CHANNEL, 1u,
                                                    (uint16_t)AA_BOOTSTRAP_MTU,
                                                    &ctx->local_addr, &handle,
                                                    on_rfcomm_event, ctx);
    bs_log("rfcomm: create channel %u -> rc=%u handle=%u", AA_BOOTSTRAP_CHANNEL,
           (unsigned)rc, (unsigned)handle);
    return rc == 0u;
}

__attribute__((constructor)) static void aa_bootstrap_ctor(void)
{
    const char *armed = getenv(AA_BOOTSTRAP_MARKER);
    if (!armed || !*armed || *armed == '0') return;   /* dormant */
    g_armed = true;
    bs_log("aa_bootstrap: armed by %s=1", AA_BOOTSTRAP_MARKER);
    /* vbtd registers its own profiles during start-up; publishing an SDP record
     * before its database exists would fail silently.  The constructor therefore
     * waits for the stack to settle rather than racing it.  The delay is bounded
     * and configurable so a test can set it to zero. */
    const char *delay = getenv("AA_BOOTSTRAP_DELAY_MS");
    int ms = delay ? (int)parse_uint(delay) : 4000;
    if (ms > 0) usleep((useconds_t)ms * 1000u);
    if (!aa_bootstrap_start(NULL))
        bs_log("aa_bootstrap: start refused; the vendor stack is untouched");
}
