/* SPDX-FileCopyrightText: 2026 The SCOURGE Project contributors
 * SPDX-License-Identifier: AGPL-3.0-only
 *
 * Opened-channel pass-through hooks for the bridge fallback. Control-channel
 * negotiation remains owned by each session; the router only forwards data
 * messages after both sides have independently opened that channel.
 */
#include "aa_bridge_router.h"

#include <string.h>

#include "aa_channels.h"

static bool phone_to_car(void *context, uint8_t channel, uint16_t message_id,
                         const uint8_t *body, size_t body_len)
{
    aa_bridge_router *router = context;
    if (router == NULL || !router->attached)
        return false;
    if (channel == (uint8_t)AA_CHANNEL_SENSOR) {
        router->sensor_local_messages++;
        return false;
    }

    const aa_mirror_session_status status =
        aa_mirror_session_send_channel_message(router->car_session, channel,
                                               message_id, body, body_len);
    if (status != AA_MIRROR_SESSION_OK) {
        router->rejected_routes++;
        return false;
    }
    router->phone_to_car_messages++;
    /* Keep phone NAVIGATION visible to the existing aa_bridge observer. */
    return channel != (uint8_t)AA_CHANNEL_NAVIGATION;
}

static bool car_to_phone(void *context, uint8_t channel, uint16_t message_id,
                         const uint8_t *body, size_t body_len)
{
    aa_bridge_router *router = context;
    if (router == NULL || !router->attached)
        return false;
    if (channel == (uint8_t)AA_CHANNEL_SENSOR) {
        router->sensor_local_messages++;
        return false;
    }

    const aa_session_status status =
        aa_session_send_channel_message(router->phone_session, channel,
                                        message_id, body, body_len);
    if (status != AA_SESSION_OK) {
        router->rejected_routes++;
        return false;
    }
    router->car_to_phone_messages++;
    /* NAVIGATION remains visible to a local observer (e.g. aa_bridge). */
    return channel != (uint8_t)AA_CHANNEL_NAVIGATION;
}

aa_bridge_router_status aa_bridge_router_attach(aa_bridge_router *router,
                                                aa_session *phone_session,
                                                aa_mirror_session *car_session)
{
    if (router == NULL || phone_session == NULL || car_session == NULL)
        return AA_BRIDGE_ROUTER_ERR_ARGUMENT;
    memset(router, 0, sizeof *router);
    router->phone_session = phone_session;
    router->car_session = car_session;
    router->attached = true;
    aa_session_set_channel_handler(phone_session, phone_to_car, router);
    aa_mirror_session_set_message_handler(car_session, car_to_phone, router);
    return AA_BRIDGE_ROUTER_OK;
}

void aa_bridge_router_detach(aa_bridge_router *router)
{
    if (router == NULL || !router->attached)
        return;
    aa_session_set_channel_handler(router->phone_session, NULL, NULL);
    aa_mirror_session_set_message_handler(router->car_session, NULL, NULL);
    router->attached = false;
}
