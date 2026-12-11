/* SPDX-FileCopyrightText: 2026 The SCOURGE Project contributors
 * SPDX-License-Identifier: AGPL-3.0-only
 *
 * Transport-neutral composition of the two AA session roles for a
 * message-level pass-through bridge. USB/AOA and the MICOM sender are adapters
 * outside this module; media bytes are relayed without interpreting them.
 */
#ifndef AA_BRIDGE_RUNTIME_H
#define AA_BRIDGE_RUNTIME_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "aa_bridge.h"
#include "aa_bridge_router.h"
#include "aa_mirror_session.h"
#include "aa_session.h"

#ifdef __cplusplus
extern "C" {
#endif

typedef enum {
    AA_BRIDGE_RUNTIME_OK = 0,
    AA_BRIDGE_RUNTIME_ERR_ARGUMENT = -1,
    AA_BRIDGE_RUNTIME_ERR_STATE = -2,
    AA_BRIDGE_RUNTIME_ERR_PHONE = -3,
    AA_BRIDGE_RUNTIME_ERR_CAR = -4,
    AA_BRIDGE_RUNTIME_ERR_FEATURE = -5,
    AA_BRIDGE_RUNTIME_ERR_ROUTER = -6
} aa_bridge_runtime_status;

typedef struct {
    /* The HU role toward the phone and phone role toward the HU/dongle. */
    aa_session phone;
    aa_mirror_session car;
    aa_bridge features;
    aa_bridge_router router;
    bool initialized;
    bool phone_started;
} aa_bridge_runtime;

/* The caller owns both TLS providers and their contexts; they must outlive the
 * runtime. The runtime owns only fixed-size protocol state and allocates nothing. */
aa_bridge_runtime_status aa_bridge_runtime_init(aa_bridge_runtime *runtime,
                                                const aa_tls_provider *phone_provider,
                                                const aa_tls_provider *car_provider,
                                                uint16_t major, uint16_t minor);
void aa_bridge_runtime_detach(aa_bridge_runtime *runtime);

/* Start the HU-to-phone session once a phone-side transport is ready. The car
 * side starts when its transport feeds the HU's first version frame. */
aa_bridge_runtime_status aa_bridge_runtime_start_phone(aa_bridge_runtime *runtime,
                                                       aa_session_out *out);
aa_bridge_runtime_status aa_bridge_runtime_feed_phone(aa_bridge_runtime *runtime,
                                                       const uint8_t *data, size_t len,
                                                       aa_session_out *out);
aa_bridge_runtime_status aa_bridge_runtime_feed_car(aa_bridge_runtime *runtime,
                                                    const uint8_t *data, size_t len,
                                                    aa_mirror_session_out *out);

/* Battery is the sole EV source; the underlying session emits only after the
 * phone has requested and started the SENSOR energy event. */
aa_bridge_runtime_status aa_bridge_runtime_update_vehicle(
    aa_bridge_runtime *runtime, const aa_sensor_vehicle *vehicle);

/* A transport drains the phone/car frame queues after each feed. */
bool aa_bridge_runtime_phone_peek(const aa_bridge_runtime *runtime,
                                  const uint8_t **data, size_t *len);
void aa_bridge_runtime_phone_consume(aa_bridge_runtime *runtime);
size_t aa_bridge_runtime_phone_pending(const aa_bridge_runtime *runtime);
bool aa_bridge_runtime_car_peek(const aa_bridge_runtime *runtime,
                                const uint8_t **data, size_t *len);
void aa_bridge_runtime_car_consume(aa_bridge_runtime *runtime);
size_t aa_bridge_runtime_car_pending(const aa_bridge_runtime *runtime);

/* NAVIGATION becomes a bounded output queue; a separate parked-car-gated MICOM
 * sender must consume it. This module never writes CAN or MICOM itself. */
size_t aa_bridge_runtime_hud_pending(const aa_bridge_runtime *runtime);
bool aa_bridge_runtime_hud_peek(const aa_bridge_runtime *runtime,
                                aa_bridge_output *output);
void aa_bridge_runtime_hud_consume(aa_bridge_runtime *runtime);

const char *aa_bridge_runtime_status_name(aa_bridge_runtime_status status);

#ifdef __cplusplus
}
#endif

#endif /* AA_BRIDGE_RUNTIME_H */
