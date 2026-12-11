/* SPDX-FileCopyrightText: 2026 The SCOURGE Project contributors
 * SPDX-License-Identifier: AGPL-3.0-only
 *
 * The profile registry is deliberately narrow: first target is the owner's
 * 2021 Ioniq 5 Long Range RWD. Pack label documents identity; it is not live or
 * assumed capacity, which always comes from Battery telemetry.
 */
#include "aa_vehicle_profile.h"

#include <string.h>

static const aa_vehicle_profile g_profiles[] = {
    {AA_VEHICLE_PROFILE_IONIQ5_2021_LR_RWD, "Hyundai", "IONIQ 5", 2021u,
     "Long Range 72.4/72.6 kWh", "RWD", 72600u},
};

const aa_vehicle_profile *aa_vehicle_profile_find(const char *id)
{
    if (id == NULL || id[0] == '\0')
        return NULL;
    for (size_t i = 0u; i < sizeof g_profiles / sizeof g_profiles[0]; i++) {
        if (strcmp(id, g_profiles[i].id) == 0)
            return &g_profiles[i];
    }
    return NULL;
}

bool aa_vehicle_profile_ev_allowed(const char *id, bool verified)
{
    return verified && aa_vehicle_profile_find(id) != NULL;
}
