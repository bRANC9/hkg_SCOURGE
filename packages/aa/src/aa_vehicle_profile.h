/* SPDX-FileCopyrightText: 2026 The SCOURGE Project contributors
 * SPDX-License-Identifier: AGPL-3.0-only
 *
 * Static vehicle identity profiles. A profile identifies hardware/configuration
 * only; live SoC and capacity remain sourced from Battery /status. EV publishing
 * requires both a registered profile and explicit verification by the caller.
 */
#ifndef AA_VEHICLE_PROFILE_H
#define AA_VEHICLE_PROFILE_H

#include <stdbool.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

#define AA_VEHICLE_PROFILE_IONIQ5_2021_LR_RWD "ioniq5-2021-lr-rwd"

typedef struct {
    const char *id;
    const char *manufacturer;
    const char *model;
    uint16_t model_year;
    const char *pack;
    const char *drivetrain;
    /* Usable pack energy in Wh for this verified profile; 0 = unknown.
     * A profile fact, consulted only when the Battery daemon publishes no
     * real capacity (its ev_capacity_wh is -1 today). Live SoC remains
     * telemetry. */
    uint32_t pack_capacity_wh;
} aa_vehicle_profile;

/* Returns a read-only registry entry, or NULL for an unsupported profile ID. */
const aa_vehicle_profile *aa_vehicle_profile_find(const char *id);

/* EV sensor data is allowed only for a registered profile that the caller has
 * explicitly verified on its target vehicle. Unknown profiles never fall back
 * to a generic Gen5W assumption. */
bool aa_vehicle_profile_ev_allowed(const char *id, bool verified);

#ifdef __cplusplus
}
#endif

#endif /* AA_VEHICLE_PROFILE_H */
