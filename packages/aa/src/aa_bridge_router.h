/* SPDX-FileCopyrightText: 2026 The SCOURGE Project contributors
 * SPDX-License-Identifier: AGPL-3.0-only
 *
 * Message-level relay between the head-unit-shaped phone session and the
 * phone-shaped car session. It is transport-neutral: AOA-USB and wireless-TCP
 * adapters should call the same session feed/queue APIs. Only already-opened
 * data channels are routed; SENSOR remains local so Battery can answer the phone.
 */
#ifndef AA_BRIDGE_ROUTER_H
#define AA_BRIDGE_ROUTER_H

#include <stdint.h>

#include "aa_mirror_session.h"
#include "aa_session.h"

#ifdef __cplusplus
extern "C" {
#endif

typedef enum {
    AA_BRIDGE_ROUTER_OK = 0,
    AA_BRIDGE_ROUTER_ERR_ARGUMENT = -1
} aa_bridge_router_status;

typedef struct {
    aa_session *phone_session;
    aa_mirror_session *car_session;
    uint32_t phone_to_car_messages;
    uint32_t car_to_phone_messages;
    uint32_t sensor_local_messages;
    uint32_t rejected_routes;
    bool attached;
} aa_bridge_router;

/* Attach synchronous channel hooks. Both sessions must outlive the router.
 * Existing navigation observers remain installed and still see NAVIGATION. */
aa_bridge_router_status aa_bridge_router_attach(aa_bridge_router *router,
                                                aa_session *phone_session,
                                                aa_mirror_session *car_session);
void aa_bridge_router_detach(aa_bridge_router *router);

#ifdef __cplusplus
}
#endif

#endif /* AA_BRIDGE_ROUTER_H */
