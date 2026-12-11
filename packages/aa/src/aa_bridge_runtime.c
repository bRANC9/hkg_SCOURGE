/* SPDX-FileCopyrightText: 2026 The SCOURGE Project contributors
 * SPDX-License-Identifier: AGPL-3.0-only
 *
 * Transport-neutral paired-session coordinator. Physical USB/AOA, TLS
 * provisioning, and the parked-car-gated cluster sender are separate layers.
 */
#include "aa_bridge_runtime.h"

#include <string.h>

static aa_bridge_runtime_status phone_status(aa_session_status status)
{
    return status == AA_SESSION_OK ? AA_BRIDGE_RUNTIME_OK : AA_BRIDGE_RUNTIME_ERR_PHONE;
}

static aa_bridge_runtime_status car_status(aa_mirror_session_status status)
{
    return status == AA_MIRROR_SESSION_OK ? AA_BRIDGE_RUNTIME_OK : AA_BRIDGE_RUNTIME_ERR_CAR;
}

aa_bridge_runtime_status aa_bridge_runtime_init(aa_bridge_runtime *runtime,
                                                const aa_tls_provider *phone_provider,
                                                const aa_tls_provider *car_provider,
                                                uint16_t major, uint16_t minor)
{
    if (runtime == NULL || phone_provider == NULL || car_provider == NULL)
        return AA_BRIDGE_RUNTIME_ERR_ARGUMENT;

    memset(runtime, 0, sizeof *runtime);
    if (aa_session_reset(&runtime->phone, phone_provider, major, minor) != AA_SESSION_OK)
        return AA_BRIDGE_RUNTIME_ERR_PHONE;
    if (aa_mirror_session_reset(&runtime->car, car_provider, major, minor) !=
        AA_MIRROR_SESSION_OK)
        return AA_BRIDGE_RUNTIME_ERR_CAR;
    if (aa_bridge_init(&runtime->features, &runtime->phone) != AA_BRIDGE_OK)
        return AA_BRIDGE_RUNTIME_ERR_FEATURE;
    if (aa_bridge_router_attach(&runtime->router, &runtime->phone, &runtime->car) !=
        AA_BRIDGE_ROUTER_OK) {
        aa_bridge_detach(&runtime->features);
        return AA_BRIDGE_RUNTIME_ERR_ROUTER;
    }
    runtime->initialized = true;
    return AA_BRIDGE_RUNTIME_OK;
}

void aa_bridge_runtime_detach(aa_bridge_runtime *runtime)
{
    if (runtime == NULL || !runtime->initialized)
        return;
    aa_bridge_router_detach(&runtime->router);
    aa_bridge_detach(&runtime->features);
    runtime->initialized = false;
    runtime->phone_started = false;
}

aa_bridge_runtime_status aa_bridge_runtime_start_phone(aa_bridge_runtime *runtime,
                                                       aa_session_out *out)
{
    if (runtime == NULL || out == NULL)
        return AA_BRIDGE_RUNTIME_ERR_ARGUMENT;
    if (!runtime->initialized || runtime->phone_started)
        return AA_BRIDGE_RUNTIME_ERR_STATE;
    const aa_bridge_runtime_status status = phone_status(aa_session_start(&runtime->phone, out));
    if (status == AA_BRIDGE_RUNTIME_OK)
        runtime->phone_started = true;
    return status;
}

aa_bridge_runtime_status aa_bridge_runtime_feed_phone(aa_bridge_runtime *runtime,
                                                       const uint8_t *data, size_t len,
                                                       aa_session_out *out)
{
    if (runtime == NULL || out == NULL || (data == NULL && len != 0u))
        return AA_BRIDGE_RUNTIME_ERR_ARGUMENT;
    if (!runtime->initialized || !runtime->phone_started)
        return AA_BRIDGE_RUNTIME_ERR_STATE;
    return phone_status(aa_session_feed(&runtime->phone, data, len, out));
}

aa_bridge_runtime_status aa_bridge_runtime_feed_car(aa_bridge_runtime *runtime,
                                                    const uint8_t *data, size_t len,
                                                    aa_mirror_session_out *out)
{
    if (runtime == NULL || out == NULL || (data == NULL && len != 0u))
        return AA_BRIDGE_RUNTIME_ERR_ARGUMENT;
    if (!runtime->initialized)
        return AA_BRIDGE_RUNTIME_ERR_STATE;
    return car_status(aa_mirror_session_feed(&runtime->car, data, len, out));
}

aa_bridge_runtime_status aa_bridge_runtime_update_vehicle(
    aa_bridge_runtime *runtime, const aa_sensor_vehicle *vehicle)
{
    if (runtime == NULL || vehicle == NULL)
        return AA_BRIDGE_RUNTIME_ERR_ARGUMENT;
    if (!runtime->initialized)
        return AA_BRIDGE_RUNTIME_ERR_STATE;
    return aa_bridge_update_vehicle(&runtime->features, vehicle) == AA_BRIDGE_OK
               ? AA_BRIDGE_RUNTIME_OK
               : AA_BRIDGE_RUNTIME_ERR_FEATURE;
}

bool aa_bridge_runtime_phone_peek(const aa_bridge_runtime *runtime,
                                  const uint8_t **data, size_t *len)
{
    return runtime != NULL && runtime->initialized &&
           aa_session_peek(&runtime->phone, data, len);
}

void aa_bridge_runtime_phone_consume(aa_bridge_runtime *runtime)
{
    if (runtime != NULL && runtime->initialized)
        aa_session_consume(&runtime->phone);
}

size_t aa_bridge_runtime_phone_pending(const aa_bridge_runtime *runtime)
{
    return runtime != NULL && runtime->initialized ? aa_session_pending(&runtime->phone) : 0u;
}

bool aa_bridge_runtime_car_peek(const aa_bridge_runtime *runtime,
                                const uint8_t **data, size_t *len)
{
    return runtime != NULL && runtime->initialized &&
           aa_mirror_session_peek(&runtime->car, data, len);
}

void aa_bridge_runtime_car_consume(aa_bridge_runtime *runtime)
{
    if (runtime != NULL && runtime->initialized)
        aa_mirror_session_consume(&runtime->car);
}

size_t aa_bridge_runtime_car_pending(const aa_bridge_runtime *runtime)
{
    return runtime != NULL && runtime->initialized
               ? aa_mirror_session_pending(&runtime->car)
               : 0u;
}

size_t aa_bridge_runtime_hud_pending(const aa_bridge_runtime *runtime)
{
    return runtime != NULL && runtime->initialized ? aa_bridge_pending(&runtime->features) : 0u;
}

bool aa_bridge_runtime_hud_peek(const aa_bridge_runtime *runtime,
                                aa_bridge_output *output)
{
    return runtime != NULL && runtime->initialized &&
           aa_bridge_peek(&runtime->features, output);
}

void aa_bridge_runtime_hud_consume(aa_bridge_runtime *runtime)
{
    if (runtime != NULL && runtime->initialized)
        aa_bridge_consume(&runtime->features);
}

const char *aa_bridge_runtime_status_name(aa_bridge_runtime_status status)
{
    switch (status) {
    case AA_BRIDGE_RUNTIME_OK:
        return "ok";
    case AA_BRIDGE_RUNTIME_ERR_ARGUMENT:
        return "argument";
    case AA_BRIDGE_RUNTIME_ERR_STATE:
        return "state";
    case AA_BRIDGE_RUNTIME_ERR_PHONE:
        return "phone-session";
    case AA_BRIDGE_RUNTIME_ERR_CAR:
        return "car-session";
    case AA_BRIDGE_RUNTIME_ERR_FEATURE:
        return "feature-bridge";
    case AA_BRIDGE_RUNTIME_ERR_ROUTER:
        return "router";
    }
    return "unknown";
}
