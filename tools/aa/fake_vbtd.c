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
static bool g_controller_up;
static bool g_dm_ready;
static _Thread_local bool g_in_bt_task;
static unsigned g_posts;
static unsigned g_posts_before_ready;
static void (*g_dispatch)(void *);
static void *g_dispatch_arg;
static aa_vbtd_port_event_cb g_port_event_cb;
static uint32_t g_port_event_mask;
static aa_vbtd_bd_addr g_local_addr = {{0x12u,0x34u,0x56u,0x78u,0x9au,0xbcu}};
static aa_vbtd_bd_addr g_rfcomm_addr;
static unsigned g_read_calls;
static unsigned g_write_calls;
static uint16_t g_last_read_len;
static uint16_t g_last_write_len;
static uint32_t g_last_mgmt_event;
static uint8_t g_fake_context;
static void phone_main(void);
static void fake_connect_phone(void);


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

/* ---- vendor task startup ------------------------------------------------- */

uint8_t BTM_IsDeviceUp(void)
{
    pthread_mutex_lock(&g_lock);
    const bool ready = g_controller_up;
    pthread_mutex_unlock(&g_lock);
    return (uint8_t)ready;
}

uint8_t bta_sys_is_register(uint8_t subsystem)
{
    pthread_mutex_lock(&g_lock);
    const bool ready = g_dm_ready && subsystem == AA_VBTD_DM_SUBSYSTEM;
    pthread_mutex_unlock(&g_lock);
    return (uint8_t)ready;
}

void bta_dmexecutecallback(void (*callback)(void *), void *context)
{
    pthread_mutex_lock(&g_lock);
    g_posts++;
    if (!g_controller_up || !g_dm_ready) g_posts_before_ready++;
    g_dispatch = callback;
    g_dispatch_arg = context;
    pthread_mutex_unlock(&g_lock);
}

void fake_vbtd_run(bool enable_dm)
{
    pthread_mutex_lock(&g_lock);
    g_controller_up = true;
    pthread_mutex_unlock(&g_lock);
    /* The constructor has returned; controller-up alone must not queue AA. */
    (void)usleep(220000u);
    pthread_mutex_lock(&g_lock);
    g_dm_ready = enable_dm;
    pthread_mutex_unlock(&g_lock);
    for (unsigned attempt = 0; attempt < 120u; attempt++) {
        pthread_mutex_lock(&g_lock);
        void (*callback)(void *) = g_dispatch;
        void *arg = g_dispatch_arg;
        pthread_mutex_unlock(&g_lock);
        if (callback) {
            g_in_bt_task = true;
            callback(arg);
            g_in_bt_task = false;
            fake_connect_phone();
            return;
        }
        (void)usleep(10000u);
    }
}

void BTM_GetLocalDeviceAddr(aa_vbtd_bd_addr *address)
{
    if (address) *address = g_local_addr;
}

/* ---- SDP ---------------------------------------------------------------- */

uint32_t SDP_CreateRecord(void)
{
    if (!g_in_bt_task) return 0u;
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

bool SDP_AddUuidSequence(uint32_t handle, uint16_t attr_id, uint16_t count,
                         const uint16_t *uuids)
{
    fake_log("fake: SDP_AddUuidSequence handle=%u attr=0x%04x count=%u",
             (unsigned)handle, (unsigned)attr_id, (unsigned)count);
    if (handle != g_handle || !uuids || count == 0u || count > 16u) return false;
    fake_attr *slot = attr_slot(attr_id);
    if (!slot) return false;
    slot->attr_id = attr_id;
    slot->type = AA_VBTD_SDP_TYPE_SEQ;
    slot->len = (uint16_t)(count * 3u);
    for (uint16_t i = 0u; i < count; i++) {
        slot->value[i * 3u] = 0x19u;
        slot->value[i * 3u + 1u] = (uint8_t)(uuids[i] >> 8);
        slot->value[i * 3u + 2u] = (uint8_t)uuids[i];
    }
    return true;
}

bool SDP_AddProfileDescriptorList(uint32_t handle, uint16_t uuid16, uint16_t version)
{
    fake_log("fake: SDP_AddProfileDescriptorList handle=%u uuid=0x%04x version=0x%04x",
             (unsigned)handle, (unsigned)uuid16, (unsigned)version);
    if (handle != g_handle) return false;
    fake_attr *slot = attr_slot(AA_VBTD_ATTR_BLUETOOTH_PROFILE_DESCRIPTOR_LIST);
    if (!slot) return false;
    slot->attr_id = AA_VBTD_ATTR_BLUETOOTH_PROFILE_DESCRIPTOR_LIST;
    slot->type = AA_VBTD_SDP_TYPE_SEQ;
    slot->len = 8u;
    slot->value[0] = 0x35u;
    slot->value[1] = 0x06u;
    slot->value[2] = 0x19u;
    slot->value[3] = (uint8_t)(uuid16 >> 8);
    slot->value[4] = (uint8_t)uuid16;
    slot->value[5] = 0x09u;
    slot->value[6] = (uint8_t)(version >> 8);
    slot->value[7] = (uint8_t)version;
    return true;
}

/* ---- RFCOMM / port ------------------------------------------------------ */

uint16_t PORT_WriteData(uint16_t port_handle, const uint8_t *buf, uint16_t len,
                        uint16_t *written_len)
{
    if (!written_len) return 9u;
    *written_len = 0u;
    if (port_handle != g_port || !buf) return 10u;
    fake_log("fake: PORT_WriteData port=%u len=%u", (unsigned)port_handle, (unsigned)len);
    pthread_mutex_lock(&g_lock);
    if (g_from_adapter_len + len <= sizeof g_from_adapter) {
        memcpy(g_from_adapter + g_from_adapter_len, buf, len);
        g_from_adapter_len += len;
        *written_len = len;
    }
    pthread_mutex_unlock(&g_lock);
    g_write_calls++;
    g_last_write_len = *written_len;
    return *written_len == len ? 0u : 10u;
}

/* HSP2 raises PORT event bit 0 for readable data; the callback drains here. */
uint16_t PORT_ReadData(uint16_t port_handle, uint8_t *buf, uint16_t max_len,
                       uint16_t *read_len)
{
    if (!read_len) return 9u;
    *read_len = 0u;
    if (port_handle != g_port || !buf || max_len == 0u) return 10u;
    pthread_mutex_lock(&g_lock);
    const size_t take = g_to_adapter_len < max_len ? g_to_adapter_len : max_len;
    if (take) {
        memcpy(buf, g_to_adapter, take);
        memmove(g_to_adapter, g_to_adapter + take, g_to_adapter_len - take);
        g_to_adapter_len -= take;
    }
    pthread_mutex_unlock(&g_lock);
    *read_len = (uint16_t)take;
    g_read_calls++;
    g_last_read_len = *read_len;
    return 0u;
}

uint16_t PORT_SetEventCallback(uint16_t port_handle, aa_vbtd_port_event_cb callback)
{
    if (port_handle != g_port || !callback) return 9u;
    g_port_event_cb = callback;
    return 0u;
}

uint16_t PORT_SetEventMask(uint16_t port_handle, uint32_t mask)
{
    if (port_handle != g_port) return 9u;
    g_port_event_mask = mask;
    return 0u;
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
static void phone_send_wpp(uint16_t message_id, const uint8_t *body, size_t body_len)
{
    uint8_t packet[AA_BTBOOT_MAX_PACKET];
    size_t packet_len = 0u;
    if (aa_btboot_pack(message_id, body, body_len, false, packet, sizeof packet,
                       &packet_len) != AA_BTBOOT_OK) {
        fake_log("fake: pack of message %u failed", (unsigned)message_id);
        return;
    }
    if (!g_port_event_cb || (g_port_event_mask & AA_VBTD_PORT_EVENT_DATA) == 0u) {
        fake_log("fake: no readable-data event callback");
        return;
    }
    /* Force WPP framing across several port events to exercise stream assembly. */
    for (size_t offset = 0u; offset < packet_len;) {
        size_t chunk = packet_len - offset;
        if (chunk > 3u) chunk = 3u;
        fake_phone_deliver(packet + offset, chunk);
        g_in_bt_task = true;
        g_port_event_cb(AA_VBTD_PORT_EVENT_DATA, &g_port, &g_fake_context);
        g_in_bt_task = false;
        offset += chunk;
    }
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

static void phone_send_hfp_slc(void)
{
    static const uint8_t commands[] =
        "AT+BRSF=1024\rAT+CIND=?\rAT+CIND?\rAT+CMER=3,0,0,1\r";
    if (!g_port_event_cb || (g_port_event_mask & AA_VBTD_PORT_EVENT_DATA) == 0u) {
        fake_log("fake: no readable-data event callback for HFP SLC");
        return;
    }
    for (size_t offset = 0u; offset < sizeof commands - 1u;) {
        size_t chunk = sizeof commands - 1u - offset;
        if (chunk > 3u) chunk = 3u;
        fake_phone_deliver(commands + offset, chunk);
        g_in_bt_task = true;
        g_port_event_cb(AA_VBTD_PORT_EVENT_DATA, &g_port, &g_fake_context);
        g_in_bt_task = false;
        offset += chunk;
    }
    fake_log("fake: phone sent fragmented HFP SLC commands");
}

static void phone_main(void)
{
    const char *hfp_probe = getenv("AA_BOOTSTRAP_HFP_AG_PROBE");
    if (hfp_probe != NULL && strcmp(hfp_probe, "1") == 0) {
        phone_send_hfp_slc();
        return;
    }
    /* 1. Target schema: success WifiStartResponse has IP=1, port=2, status=3. */
    static const uint8_t ok_body[] = {
        0x0au, 0x09u, '1', '0', '.', '4', '2', '.', '0', '.', '1',
        0x10u, 0xa8u, 0x29u,
        0x18u, 0x00u
    };
    phone_send_wpp(AA_BTBOOT_MSG_START_RESPONSE, ok_body, sizeof ok_body);
    /* 2. ...then asks for the AP credentials (empty WifiInfoRequest). */
    phone_send_wpp(AA_BTBOOT_MSG_INFO_REQUEST, NULL, 0u);
    /* 3. The info response is parsed below from g_from_adapter. */
    fake_log("fake: phone sent start response + info request");
}

uint16_t RFCOMM_CreateConnection(uint16_t service_uuid, uint8_t scn, uint8_t is_server,
                                   uint16_t mtu, const aa_vbtd_bd_addr *bd_addr,
                                   uint16_t *p_handle, aa_vbtd_rfcomm_cb p_cb)
{
    fake_log("fake: RFCOMM_CreateConnection uuid=0x%04x scn=%u server=%u mtu=%u",
             (unsigned)service_uuid, (unsigned)scn, (unsigned)is_server, (unsigned)mtu);
    if (!g_in_bt_task || !bd_addr || !p_handle || !p_cb) return 9u;
    g_service_uuid = service_uuid;
    g_scn = scn;
    g_server_flag = is_server;
    g_mtu = mtu;
    g_rfcomm_addr = *bd_addr;
    g_cb = p_cb;
    g_cb_context = &g_fake_context;
    *p_handle = g_port;
    return 0u;
}

static void fake_connect_phone(void)
{
    if (!g_cb || g_phone_started) return;
    g_phone_started = true;
    g_in_bt_task = true;
    g_last_mgmt_event = AA_VBTD_RFCOMM_CONNECTED_EVT;
    g_cb(AA_VBTD_RFCOMM_CONNECTED_EVT, g_port, g_cb_context);
    g_in_bt_task = false;
    phone_main();
}

/* ---- result for the test ------------------------------------------------ */

/* Written as shell-style key=value so the test needs no JSON parser.  The key is
 * reported as seen/bad only: the test asserts the adapter announced the right
 * one, and no log line in this tree carries the secret. */
void fake_vbtd_dump(FILE *out)
{
    if (!out) return;
    pthread_mutex_lock(&g_lock);
    fprintf(out, "startup_posts=%u\nearly_startup_posts=%u\n", g_posts, g_posts_before_ready);
    pthread_mutex_unlock(&g_lock);
    fprintf(out, "handle=%u\n", (unsigned)g_handle);
    fprintf(out, "scn=%u\n", (unsigned)g_scn);
    fprintf(out, "server=%u\n", (unsigned)g_server_flag);
    fprintf(out, "service_uuid=0x%04x\n", (unsigned)g_service_uuid);
    fprintf(out, "mtu=%u\n", (unsigned)g_mtu);
      const bool local_addr_nonzero = g_rfcomm_addr.b[0] || g_rfcomm_addr.b[1] ||
                                      g_rfcomm_addr.b[2] || g_rfcomm_addr.b[3] ||
                                      g_rfcomm_addr.b[4] || g_rfcomm_addr.b[5];
      fprintf(out, "local_addr_nonzero=%u\n", local_addr_nonzero ? 1u : 0u);
      fprintf(out, "port_event_callback=%u\n", g_port_event_cb ? 1u : 0u);
      fprintf(out, "port_event_mask=0x%08x\n", (unsigned)g_port_event_mask);
      fprintf(out, "port_read_calls=%u\n", g_read_calls);
      fprintf(out, "port_write_calls=%u\n", g_write_calls);
      fprintf(out, "last_read_len=%u\n", (unsigned)g_last_read_len);
      fprintf(out, "last_write_len=%u\n", (unsigned)g_last_write_len);
      fprintf(out, "last_mgmt_event=%u\n", (unsigned)g_last_mgmt_event);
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
