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
 * WHAT IS INFERRED (disassembly of the vendor's own HSP2 profile):
 *   - RFCOMM_CreateConnection's argument list.  The HSP2 listener at
 *     0x80a500 calls it with edi=0x1101, esi=<server channel>, edx=1,
 *     ecx=0x80, r8=&bd_addr, r9=&handle and one stack argument (the
 *     callback).  That is seven arguments: (service_uuid, scn, is_server,
 *     mtu, bd_addr, p_handle, p_cb).
 *   - The callback shape.  hsp2_rfc_mgmt_cb_common (0x8086c0) reads its
 *     arguments as (event, port_handle, context) and switches on event
 *     values; hsp2_rfc_port_cback_common (0x808660) forwards the same shape
 *     into the profile state machine.
 *   - The event numbers in aa_vbtd_rfcomm_event below.  They are the ones the
 *     vendor profile branches on, but the mapping of number to meaning is read
 *     from the profile code, not from a header.  A real capture replaces them.
 *
 * WHAT IS NOT KNOWN AT ALL:
 *   - whether a received RFCOMM payload arrives through the RFCOMM callback as
 *     a data event or through PORT_ReadData() after PORT_SetDataCallback();
 *     the adapter handles both and logs which one fired.
 *   - the alignment/exact typedefs (BOOLEAN vs int, uint16_t vs uint32_t).
 *     The prototypes below use the widths the disassembly implies.
 *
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
#define AA_VBTD_ATTR_BLUETOOTH_PROFILE_DESCRIPTOR_LIST 0x0009u
#define AA_VBTD_ATTR_SERVICE_NAME 0x0100u

/* RFCOMM callback events.  INFERRED: the numbers the vendor HSP2 profile
 * branches on.  See the header comment. */
typedef enum {
    AA_VBTD_RFCOMM_OPEN_EVT = 1,   /* channel open; data path is usable */
    AA_VBTD_RFCOMM_CLOSE_EVT = 2,  /* peer or stack closed the channel */
    AA_VBTD_RFCOMM_DATA_EVT = 3,   /* payload received on the data channel */
    AA_VBTD_RFCOMM_FLOW_EVT = 4,   /* credit/flow state changed */
    AA_VBTD_RFCOMM_CONG_EVT = 5,   /* congestion */
    AA_VBTD_RFCOMM_ERROR_EVT = 6   /* stack-level failure */
} aa_vbtd_rfcomm_event;

/* The vendor callback: (event, port handle, context).  The context is ours. */
typedef void (*aa_vbtd_rfcomm_cb)(uint16_t event, uint16_t port_handle, void *context);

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
    bool (*sdp_add_profile_descriptor_list)(uint32_t handle, uint16_t uuid16,
                                            uint16_t version);

    /* RFCOMM.  Service uuid 0x1101 in the vendor's own usage; AA passes its own
     * 16-bit stand-in (0x1101 keeps the vendor stack on a path it already uses)
     * and the AA UUID lives in the SDP record, which is what the phone reads. */
    uint16_t (*rfcomm_create_connection)(uint16_t service_uuid, uint8_t scn, uint8_t is_server,
                                         uint16_t mtu, const aa_vbtd_bd_addr *bd_addr,
                                         uint16_t *p_handle, aa_vbtd_rfcomm_cb p_cb,
                                         void *context);
    uint16_t (*rfcomm_remove_connection)(uint16_t handle);
    uint16_t (*rfcomm_remove_server)(uint16_t handle);

    /* Port data path (the second, likely route for payload). */
    bool (*port_set_data_callback)(uint16_t port_handle, void (*cb)(uint16_t handle, void *ctx),
                                   void *context);
    int32_t (*port_read_data)(uint16_t port_handle, uint8_t *buf, uint16_t len);
    int32_t (*port_write_data)(uint16_t port_handle, const uint8_t *buf, uint16_t len);

    /* The AA bootstrap's own context pointer is passed back in the callback. */
} aa_vbtd_api;

/* Resolve every symbol from the running process.  Returns true only when the
 * set the adapter needs is present; missing names are logged by the caller. */
bool aa_vbtd_resolve(aa_vbtd_api *api);

/* Human-readable event name, for logs. */
const char *aa_vbtd_event_name(uint16_t event);

#ifdef __cplusplus
}
#endif

#endif /* VBTD_ABI_H */
