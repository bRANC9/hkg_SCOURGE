/* SPDX-FileCopyrightText: 2026 The SCOURGE Project contributors
 * SPDX-License-Identifier: AGPL-3.0-only
 *
 * bootstrap_driver — the process the bootstrap test loads both libraries into.
 *
 * The preloaded adapter starts its readiness waiter before main. The fake then
 * brings the controller and DM dispatcher up, runs the queued registration on
 * its simulated Bluetooth task and exchanges WPP with the scripted phone.
 *
 * Build and run are driven by tests/test_bootstrap.py.
 */
#define _GNU_SOURCE
#include <dlfcn.h>
#include <stdbool.h>
#include <stdio.h>
#include <stdlib.h>

int main(void)
{
    void (*dump)(FILE *) = (void (*)(FILE *))dlsym(RTLD_DEFAULT, "fake_vbtd_dump");
    void (*run)(bool) = (void (*)(bool))dlsym(RTLD_DEFAULT, "fake_vbtd_run");
    if (!dump || !run) {
        fprintf(stderr, "driver: fake_vbtd_dump not resolvable; was libvbtd_fake preloaded?\n");
        return 2;
    }
    run(getenv("FAKE_VBTD_NO_DM") == NULL);
    dump(stdout);
    return 0;
}
