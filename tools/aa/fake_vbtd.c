/* SPDX-FileCopyrightText: 2026 The SCOURGE Project contributors
 * SPDX-License-Identifier: AGPL-3.0-only
 *
 * fake_vbtd — a host-side stand-in for the vendor Bluetooth stack.
 *
 * WHY THIS EXISTS
 * ---------------
 * The AA bootstrap adapter publishes an SDP record and opens an RFCOMM channel
 * *inside* vbtd, through vbtd's exported symbols.  On the car a wrong call shape
 * does not fail a test: it takes Bluetooth down (no hands-free, no BT CarPlay)
 * and the unit needs a power cycle.  That is not a place to debug a prototype.
 *
 * This library exports the same symbol names as vbtd, so the adapter's dlsym()
 * resolves against it, records what the adapter asked for, and then plays the
 * phone: WPP start response, info request and connect status.  A disagreement
 * between the adapter and the vendor ABI shows up as a failed host test instead
 * of a dead radio.
 *
 * It is NOT a Bluetooth stack: no socket, no tty, no radio.
 *
 * Build:
 *   gcc -O2 -std=c11 -shared -fPIC -pthread -o libvbtd_fake.so fake_vbtd.c
 */
#define _GNU_SOURCE
#include <pthread.h>
#include <stdarg.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

#include "vbtd_abi.h"

#include "../../packages/aa/src/aa_btboot.h"

#define FAKE_MAX_ATTR 32
#define FAKE_MAX_BYTES 8192

typedef struct {
    uint16_t attr_id;
    uint8_t type;
    uint16_t len;
    uint8_t value[512];
} fake_attr;

static uint32_t g_handle;
static fake_attr g_attrs[FAKE_MAX_ATTR];
static uint16_t g_scn = 0xFFFFu;
static uint16_t g_service_uuid;
static uint16_t g_mtu;
static uint8_t g_server_flag = 0xFFu;
static aa_vbtd_rfcomm_cb g_cb;
static void *g_cb_context;
static uint16_t g_port = 0x0102u;
static uint8_t g_from_adapter[FAKE_MAX_BYTES];
static size_t g_from_adapter_len;
static uint8_t g_to_adapter[FAKE_MAX_BYTES];
static size_t g_to_adapter_len;

void fake_phone_deliver(const uint8_t *data, size_t len);
static pthread_mutex_t g_lock = PTHREAD_MUTEX_INITIALIZER;
static bool g_phone_started;
static char g_log_path[512];


static void fake_log(const char *fmt, ...)
{
    if (!g_log_path[0]) {
        const char *p = getenv("FAKE_VBTD_LOG");
        snprintf(g_log_path, sizeof g_log_path, "%s", p && *p ? p : "/dev/stderr");
    }
    FILE *f = fopen(g_log_path, "a");
    if (!f) return;
    va_list ap;
    va_start(ap, fmt);
    vfprintf(f, fmt, ap);
    va_end(ap);
    fputc('\n', f);
    fclose(f);
}

/* ---- SDP ---------------------------------------------------------------- */

uint32_t SDP_CreateRecord(void)
{
    memset(g_attrs, 0, sizeof g_attrs);
    g_handle = 0x00010000u;
    fake_log("fake: SDP_CreateRecord -> %u", (unsigned)g_handle);
    return g_handle;
}

static fake_attr *attr_slot(uint16_t attr_id)
{
    for (unsigned i = 0u; i < FAKE_MAX_ATTR; i++)
        if (g_attrs[i].attr_id == attr_id) return &g_attrs[i];
    for (unsigned i = 0u; i < FAKE_MAX_ATTR; i++)
        if (g_attrs[i].attr_id == 0u) return &g_attrs[i];
    return NULL;
}

bool SDP_AddServiceClassIdList(uint32_t handle, uint16_t count, const uint8_t *uuid128)
{
    fake_log("fake: SDP_AddServiceClassIdList handle=%u count=%u", (unsigned)handle,
             (unsigned)count);
    if (handle != g_handle || !uuid128) return false;
    fake_attr *slot = attr_slot(AA_VBTD_ATTR_SERVICE_CLASS_ID_LIST);
    if (!slot) return false;
    slot->attr_id = AA_VBTD_ATTR_SERVICE_CLASS_ID_LIST;
    slot->type = AA_VBTD_SDP_TYPE_UUID;
    slot->len = 16u;
    memcpy(slot->value, uuid128, 16u);
    return true;
}

bool SDP_AddAttribute(uint32_t handle, uint16_t attr_id, uint8_t type, uint16_t len,
                      const uint8_t *value)
{
    fake_log("fake: SDP_AddAttribute handle=%u attr=0x%04x type=%u len=%u", (unsigned)handle,
             (unsigned)attr_id, (unsigned)type, (unsigned)len);
    if (handle != g_handle || len > sizeof g_attrs[0].value) return false;
    fake_attr *slot = attr_slot(attr_id);
    if (!slot) return false;
    slot->attr_id = attr_id;
    slot->type = type;
    slot->len = len;
    if (len && value) memcpy(slot->value, value, len);
    return true;
}

bool SDP_AddProtocolList(uint32_t handle, uint16_t count, const uint8_t *list)
{
    /* The vendor writes a length-prefixed descriptor blob; the fake keeps it so
     * the test can prove L2CAP 3 + RFCOMM 8 were encoded. */
    fake_log("fake: SDP_AddProtocolList handle=%u count=%u", (unsigned)handle, (unsigned)count);
    if (handle != g_handle || !list) return false;
    fake_attr *slot = attr_slot(AA_VBTD_ATTR_PROTOCOL_DESCRIPTOR_LIST);
    if (!slot) return false;
    slot->attr_id = AA_VBTD_ATTR_PROTOCOL_DESCRIPTOR_LIST;
    slot->type = AA_VBTD_SDP_TYPE_SEQ;
    slot->len = 16u;
    memcpy(slot->value, list, 16u);
    return true;
}

bool SDP_AddProfileDescriptorList(uint32_t handle, uint16_t uuid16, uint16_t version)
{
    fake_log("fake: SDP_AddProfileDescriptorList handle=%u uuid=0x%04x version=0x%04x",
             (unsigned)handle, (unsigned)uuid16, (unsigned)version);
    return handle == g_handle;
}

/* ---- RFCOMM / port ------------------------------------------------------ */

int32_t PORT_WriteData(uint16_t port_handle, const uint8_t *buf, uint16_t len)
{
    fake_log("fake: PORT_WriteData port=%u len=%u", (unsigned)port_handle, (unsigned)len);
    pthread_mutex_lock(&g_lock);
    if (buf && g_from_adapter_len + len <= sizeof g_from_adapter) {
        memcpy(g_from_adapter + g_from_adapter_len, buf, len);
        g_from_adapter_len += len;
    }
    pthread_mutex_unlock(&g_lock);
    return (int32_t)len;
}

/* The adapter drains phone payload through here after a DATA event. */
int32_t PORT_ReadData(uint16_t port_handle, uint8_t *buf, uint16_t len)
{
    (void)port_handle;
    if (!buf || len == 0u) return 0;
    pthread_mutex_lock(&g_lock);
    size_t take = g_to_adapter_len < len ? g_to_adapter_len : len;
    if (take) {
        memcpy(buf, g_to_adapter, take);
        memmove(g_to_adapter, g_to_adapter + take, g_to_adapter_len - take);
        g_to_adapter_len -= take;
    }
    pthread_mutex_unlock(&g_lock);
    return (int32_t)take;
}

bool PORT_SetDataCallback(uint16_t port_handle, void (*cb)(uint16_t, void *), void *context)
{
    (void)cb; (void)context;
    fake_log("fake: PORT_SetDataCallback port=%u", (unsigned)port_handle);
    return true;
}

uint16_t RFCOMM_RemoveConnection(uint16_t handle)
{
    (void)handle;
    return 0u;
}

uint16_t RFCOMM_RemoveServer(uint16_t handle)
{
    (void)handle;
    return 0u;
}

/* ---- the scripted phone ------------------------------------------------- */

/* Push one WPP message to the adapter the way the vendor would: the payload is
 * already deframed, so the adapter sees WPP messages back to back. */
static void phone_send_wpp(uint16_t message_id, const uint8_t *body, size_t body_len,
                           bool length_includes_id)
{
    uint8_t packet[AA_BTBOOT_MAX_PACKET];
    size_t packet_len = 0u;
    if (aa_btboot_pack(message_id, body, body_len, length_includes_id, packet, sizeof packet,
                       &packet_len) != AA_BTBOOT_OK) {
        fake_log("fake: pack of message %u failed", (unsigned)message_id);
        return;
    }
    if (!g_cb) return;
    /* Queue first, then raise the event: the adapter pulls the payload with
     * PORT_ReadData from inside that callback and answers through PORT_WriteData. */
    fake_phone_deliver(packet, packet_len);
    g_cb(AA_VBTD_RFCOMM_DATA_EVT, g_port, g_cb_context);
}

void fake_phone_deliver(const uint8_t *data, size_t len)
{
    pthread_mutex_lock(&g_lock);
    if (g_to_adapter_len + len <= sizeof g_to_adapter) {
        memcpy(g_to_adapter + g_to_adapter_len, data, len);
        g_to_adapter_len += len;
    }
    pthread_mutex_unlock(&g_lock);
}

static void phone_main(void)
{
    /* 1. The phone answers the start request the adapter sent on OPEN. */
    uint8_t ok_body[2] = {0x08u, 0x00u};   /* field 1 varint 0 = success */
    phone_send_wpp(AA_BTBOOT_MSG_START_RESPONSE, ok_body, sizeof ok_body, true);
    /* 2. ...then asks for the AP credentials. */
    phone_send_wpp(AA_BTBOOT_MSG_INFO_REQUEST, NULL, 0u, true);
    /* 3. The info response is parsed below from g_from_adapter. */
    fake_log("fake: phone sent start response + info request");
}

uint16_t RFCOMM_CreateConnection(uint16_t service_uuid, uint8_t scn, uint8_t is_server,
                                 uint16_t mtu, const aa_vbtd_bd_addr *bd_addr,
                                 uint16_t *p_handle, aa_vbtd_rfcomm_cb p_cb, void *context)
{
    fake_log("fake: RFCOMM_CreateConnection uuid=0x%04x scn=%u server=%u mtu=%u",
             (unsigned)service_uuid, (unsigned)scn, (unsigned)is_server, (unsigned)mtu);
    (void)bd_addr;
    g_service_uuid = service_uuid;
    g_scn = scn;
    g_server_flag = is_server;
    g_mtu = mtu;
    g_cb = p_cb;
    g_cb_context = context;
    if (p_handle) *p_handle = g_port;
    if (p_cb) p_cb(AA_VBTD_RFCOMM_OPEN_EVT, g_port, context);
    if (!g_phone_started) {
        g_phone_started = true;
        phone_main();
    }
    return 0u;
}

/* ---- result for the test ------------------------------------------------ */

/* Written as shell-style key=value so the test needs no JSON parser.  The key is
 * reported as seen/bad only: the test asserts the adapter announced the right
 * one, and no log line in this tree carries the secret. */
void fake_vbtd_dump(FILE *out)
{
    if (!out) return;
    fprintf(out, "handle=%u\n", (unsigned)g_handle);
    fprintf(out, "scn=%u\n", (unsigned)g_scn);
    fprintf(out, "server=%u\n", (unsigned)g_server_flag);
    fprintf(out, "service_uuid=0x%04x\n", (unsigned)g_service_uuid);
    fprintf(out, "mtu=%u\n", (unsigned)g_mtu);
    for (unsigned i = 0u; i < FAKE_MAX_ATTR; i++) {
        if (g_attrs[i].attr_id == 0u) continue;
        fprintf(out, "attr_0x%04x_type=%u\n", (unsigned)g_attrs[i].attr_id,
                (unsigned)g_attrs[i].type);
        fprintf(out, "attr_0x%04x=", (unsigned)g_attrs[i].attr_id);
        for (unsigned b = 0u; b < g_attrs[i].len; b++) fprintf(out, "%02x", g_attrs[i].value[b]);
        fputc('\n', out);
    }
    fprintf(out, "adapter_bytes=%zu\n", g_from_adapter_len);
    fprintf(out, "adapter_hex=");
    for (size_t i = 0u; i < g_from_adapter_len; i++) fprintf(out, "%02x", g_from_adapter[i]);
    fputc('\n', out);
}
