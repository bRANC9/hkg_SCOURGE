/* SPDX-FileCopyrightText: 2026 The SCOURGE Project contributors
 * SPDX-License-Identifier: AGPL-3.0-only
 *
 * cluster_spot: print one aa_cluster frame as a micom-send array argument.
 * Host/on-car spotter helper for the parked-car HUD variant test: the shell
 * driver (packages/hudnav/scripts/cluster-spot-test.sh) sends each candidate
 * frame repeatedly while the owner watches the cluster/HUD and reports which
 * candidate (if any) becomes visible. This tool only encodes bytes; it does
 * no I/O. Frames come from the repo codec (packages/aa/src/aa_cluster.c).
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "../../packages/aa/src/aa_cluster.h"

static void print_array(const uint8_t *frame, size_t len)
{
    printf("array:byte:");
    for (size_t i = 0u; i < len; i++)
        printf("%s0x%02x", i == 0u ? "" : ",", frame[i]);
    printf("\n");
}

int main(int argc, char **argv)
{
    uint8_t out[AA_CLUSTER_CAN_FRAME_LEN];
    size_t len = 0u;
    aa_cluster_status rc;
    if (argc >= 2 && strcmp(argv[1], "turn") == 0 && argc == 4) {
        rc = aa_cluster_encode_turn((uint32_t)strtoul(argv[2], NULL, 10),
                                    (int64_t)strtoll(argv[3], NULL, 10),
                                    out, sizeof out, &len);
    } else if (argc == 2 && strcmp(argv[1], "turn-clear") == 0) {
        rc = aa_cluster_encode_turn_clear(out, sizeof out, &len);
    } else if (argc == 3 && strcmp(argv[1], "bar") == 0) {
        rc = aa_cluster_encode_bar((int64_t)strtoll(argv[2], NULL, 10),
                                   out, sizeof out, &len);
    } else if (argc == 4 && strcmp(argv[1], "dest") == 0) {
        rc = aa_cluster_encode_destination((int64_t)strtoll(argv[2], NULL, 10), argv[3],
                                           out, sizeof out, &len);
    } else {
        fprintf(stderr, "usage: %s turn <maneuver> <dist_m> | turn-clear | bar <dist_m> | dest <dist_m> <HH:mm>\n", argv[0]);
        return 2;
    }
    if (rc != AA_CLUSTER_OK) {
        fprintf(stderr, "cluster_spot: encode failed: %s\n", aa_cluster_status_name(rc));
        return 1;
    }
    print_array(out, len);
    return 0;
}
