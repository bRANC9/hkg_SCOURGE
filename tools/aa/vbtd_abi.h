/* SPDX-FileCopyrightText: 2026 The SCOURGE Project contributors
 * SPDX-License-Identifier: AGPL-3.0-only
 *
 * vbtd_abi.h — the vendor Bluetooth daemon's exported API, as we act on it.
 *
 * WHAT IS MEASURED (2026-11-29, live unit, vbtd_api.target + readelf):
 *   SDP_CreateRecord, SDP_AddServiceClassIdList, SDP_AddAttribute,
 *   SDP_AddProtocolList, SDP_AddProfileDescriptorList, SDP_Uuid16Create,
 *   RFCOMM_CreateConnection, RFCOMM_RemoveConnection, RFCOMM_RemoveServer,
 *   RFCOMM_DataReq, PORT_SetDataCallback, PORT_ReadData, PORT_WriteData and
 *   PORT_SetEventCallback are all DEFINED (st_shndx != SHN_UNDEF) in
 *   /app/bin/vbtd-51.  That is the condition for dlsym() to find them.
 *
 * WHAT IS OBSERVED by REA/Ghidra on both vbtd-51 and vbtd-63:
 *   - RFCOMM_CreateConnection takes seven arguments; its final callback is the
 *     RFCOMM management callback (not the PORT event callback). HSP2 calls it
 *     with UUID 0x1101, a server channel, is_server=1, MTU=0x80, a non-null
 *     local Bluetooth address, output handle, and callback.
 *   - The management callback is (event, port_handle, context). HSP2 handles
 *     events 0 (connected), 0x10 (disconnected), and 0x18 (retry/failure).
 *   - HSP2 separately registers PORT_SetEventCallback(handle, callback) and
 *     PORT_SetEventMask(handle, 0x8201); its port callback tests event bit 0
 *     and then its state machine drains PORT_ReadData.
 *   - PORT_ReadData and PORT_WriteData each take (handle, buffer, length,
 *     out_length) and return a status code (0 is success). PORT_SetDataCallback
 *     takes only (handle, callback); BTA-DG callback is (handle, data, len).
 *   - BTM_GetLocalDeviceAddr synchronously fills a six-byte Bluetooth address.
 *
 * These are static vendor observations, not proof that the same callbacks cover
 * every RFCOMM service. There is still no on-car WPP data capture.

 * Nothing here allocates.  This header is the single statement of the ABI that
 * both the adapter and the host fake implement, so a disagreement shows up as a
 * failing test instead of a crashed Bluetooth stack on the car.
 */

#ifndef VBTD_ABI_H
#define VBTD_ABI_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

/* Bluetooth device address, as the vendor stack passes it around. */
typedef struct {
    uint8_t b[6];
} aa_vbtd_bd_addr;

/* SDP data element types (SDP spec: type = header >> 3). */
#define AA_VBTD_SDP_TYPE_UINT 1u
#define AA_VBTD_SDP_TYPE_UUID 3u
#define AA_VBTD_SDP_TYPE_TEXT 4u
#define AA_VBTD_SDP_TYPE_SEQ 6u

/* Attribute ids the AA record uses. */
#define AA_VBTD_ATTR_SERVICE_CLASS_ID_LIST 0x0001u
#define AA_VBTD_ATTR_PROTOCOL_DESCRIPTOR_LIST 0x0004u
#define AA_VBTD_ATTR_BROWSE_GROUP_LIST 0x0005u
#define AA_VBTD_ATTR_LANGUAGE_BASE 0x0006u
#define AA_VBTD_ATTR_BLUETOOTH_PROFILE_DESCRIPTOR_LIST 0x0009u
#define AA_VBTD_ATTR_SERVICE_NAME 0x0100u
#define AA_VBTD_ATTR_LANGUAGE_BASE 0x0006u

#define AA_VBTD_UUID_HFP_AG 0x111fu
#define AA_VBTD_UUID_HFP_PROFILE 0x111eu
#define AA_VBTD_HFP_VERSION_1_8 0x0108u
#define AA_VBTD_HFP_AG_PROBE_CHANNEL 8u

#define AA_VBTD_UUID_HFP_AG 0x111fu
#define AA_VBTD_UUID_HFP_PROFILE 0x111eu
#define AA_VBTD_HFP_VERSION_1_8 0x0108u
#define AA_VBTD_HFP_AG_PROBE_CHANNEL 8u

/* RFCOMM management events observed in HSP2's RFCOMM_CreateConnection callback. */
typedef enum {
    AA_VBTD_RFCOMM_CONNECTED_EVT = 0,
    AA_VBTD_RFCOMM_DISCONNECTED_EVT = 0x10,
    AA_VBTD_RFCOMM_RETRY_EVT = 0x18
} aa_vbtd_rfcomm_event;

#define AA_VBTD_PORT_EVENT_DATA 0x00000001u
#define AA_VBTD_PORT_EVENT_MASK 0x00008201u

typedef void (*aa_vbtd_rfcomm_cb)(uint32_t event, uint16_t port_handle, void *context);
typedef void (*aa_vbtd_port_event_cb)(uint32_t events, void *port_state, void *context);

/* Startup API observed in vbtd-51/-63. The dispatcher takes a callback and
 * opaque argument, and posts it to the vendor Device Manager task (event 0x011f).
 * Check controller/dispatcher readiness before calling it from the waiter. */
#define AA_VBTD_DM_SUBSYSTEM 1u

typedef struct {
    uint8_t (*is_device_up)(void);
    uint8_t (*is_registered)(uint8_t subsystem);
    void (*post)(void (*callback)(void *), void *context);
} aa_vbtd_startup;

/* Function table filled by dlsym(RTLD_DEFAULT, ...) in the adapter, and by a
 * static table in the host fake.  Every member is optional: a NULL is reported
 * as "symbol missing" and the adapter refuses to register anything. */
typedef struct {
    /* SDP.  CreateRecord returns a record handle (0 = failure). */
    uint32_t (*sdp_create_record)(void);
    bool (*sdp_add_service_class_id_list)(uint32_t handle, uint16_t count,
                                          const uint8_t *uuid128_be);
    bool (*sdp_add_attribute)(uint32_t handle, uint16_t attr_id, uint8_t type,
                              uint16_t len, const uint8_t *value);
    bool (*sdp_add_protocol_list)(uint32_t handle, uint16_t count, const uint8_t *list);
    bool (*sdp_add_uuid_sequence)(uint32_t handle, uint16_t attr_id, uint16_t count,
                                  const uint16_t *uuids);
    bool (*sdp_add_profile_descriptor_list)(uint32_t handle, uint16_t uuid16,
                                            uint16_t version);

    /* HSP2 server path. The final RFCOMM_CreateConnection argument is the
     * management callback; the API does not take a separate callback context. */
    void (*btm_get_local_device_addr)(aa_vbtd_bd_addr *address);
    uint16_t (*rfcomm_create_connection)(uint16_t service_uuid, uint8_t scn, uint8_t is_server,
                                         uint16_t mtu, const aa_vbtd_bd_addr *bd_addr,
                                         uint16_t *p_handle, aa_vbtd_rfcomm_cb p_cb);
    uint16_t (*rfcomm_remove_connection)(uint16_t handle);
    uint16_t (*rfcomm_remove_server)(uint16_t handle);

    /* HSP2 port-event path: bit 0 signals readable data; drain PORT_ReadData. */
    uint16_t (*port_set_event_callback)(uint16_t port_handle, aa_vbtd_port_event_cb callback);
    uint16_t (*port_set_event_mask)(uint16_t port_handle, uint32_t mask);
    uint16_t (*port_read_data)(uint16_t port_handle, uint8_t *buf, uint16_t max_len,
                               uint16_t *read_len);
    uint16_t (*port_write_data)(uint16_t port_handle, const uint8_t *buf, uint16_t len,
                                uint16_t *written_len);

    /* The AA bootstrap's own context pointer is passed back in the callback. */
} aa_vbtd_api;

/* Resolve every symbol from the running process.  Returns true only when the
 * set the adapter needs is present; missing names are logged by the caller. */
bool aa_vbtd_resolve(aa_vbtd_api *api);

/* Human-readable event name, for logs. */
const char *aa_vbtd_event_name(uint32_t event);

#ifdef __cplusplus
}
#endif

#endif /* VBTD_ABI_H */
