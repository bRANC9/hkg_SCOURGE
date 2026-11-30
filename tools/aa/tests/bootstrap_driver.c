/* SPDX-FileCopyrightText: 2026 The SCOURGE Project contributors
 * SPDX-License-Identifier: AGPL-3.0-only
 *
 * bootstrap_driver — the process the bootstrap test loads both libraries into.
 *
 * It does nothing itself: aa_bootstrap's constructor runs first (LD_PRELOAD),
 * resolves the vendor symbols against fake_vbtd, registers the record, opens the
 * channel and exchanges the WPP packets with the scripted phone.  This program
 * then asks the fake what it saw.
 *
 * Build and run are driven by tests/test_bootstrap.py.
 */
#define _GNU_SOURCE
#include <dlfcn.h>
#include <stdio.h>

int main(void)
{
    void (*dump)(FILE *) = (void (*)(FILE *))dlsym(RTLD_DEFAULT, "fake_vbtd_dump");
    if (!dump) {
        fprintf(stderr, "driver: fake_vbtd_dump not resolvable; was libvbtd_fake preloaded?\n");
        return 2;
    }
    dump(stdout);
    return 0;
}
