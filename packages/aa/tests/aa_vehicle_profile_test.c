/* SPDX-FileCopyrightText: 2026 The SCOURGE Project contributors
 * SPDX-License-Identifier: AGPL-3.0-only
 */
#include <stdio.h>
#include <string.h>

#include "../src/aa_vehicle_profile.h"

static unsigned g_failures;

static void check(const char *name, bool condition)
{
    if (!condition) {
        g_failures++;
        (void)fprintf(stderr, "FAIL %s\n", name);
    }
}

int main(void)
{
    const aa_vehicle_profile *profile =
        aa_vehicle_profile_find(AA_VEHICLE_PROFILE_IONIQ5_2021_LR_RWD);
    check("registered own profile", profile != NULL);
    check("profile identity", profile != NULL &&
                                   strcmp(profile->manufacturer, "Hyundai") == 0 &&
                                   strcmp(profile->model, "IONIQ 5") == 0 &&
                                   profile->model_year == 2021u &&
                                   strcmp(profile->drivetrain, "RWD") == 0);
    check("pack is identity only", profile != NULL &&
                                      strcmp(profile->pack, "Long Range 72.4/72.6 kWh") == 0);
    check("known but unverified profile disabled",
          !aa_vehicle_profile_ev_allowed(AA_VEHICLE_PROFILE_IONIQ5_2021_LR_RWD, false));
    check("explicitly verified profile enabled",
          aa_vehicle_profile_ev_allowed(AA_VEHICLE_PROFILE_IONIQ5_2021_LR_RWD, true));
    check("generic Gen5W unsupported",
          aa_vehicle_profile_find("gen5w-generic") == NULL &&
              !aa_vehicle_profile_ev_allowed("gen5w-generic", true));
    check("missing profile disabled", !aa_vehicle_profile_ev_allowed(NULL, true));
    if (g_failures != 0u)
        return 1;
    (void)puts("aa_vehicle_profile: all checks passed");
    return 0;
}
