/* SPDX-FileCopyrightText: 2026 The SCOURGE Project contributors
 * SPDX-License-Identifier: AGPL-3.0-only
 */
#define _GNU_SOURCE
#include <fcntl.h>
#include <stdbool.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>
#include "../transport/aa_wpp_fifo.h"

static int failures;
static void check(const char *name, bool ok)
{
    if (!ok) { failures++; fprintf(stderr, "FAIL %s\n", name); }
}

static void test_pipe_fragment_and_write(void)
{
    int rx[2], tx[2];
    aa_wpp_fifo fifo;
    uint16_t id = 0u;
    uint8_t body[16];
    size_t body_len = 0u;
    const uint8_t incoming[] = {0, 2, 0, 7, 0x18, 0};
    uint8_t outgoing[32];
    check("create pipes", pipe(rx) == 0 && pipe(tx) == 0);
    check("init caller fds", aa_wpp_fifo_init_fds(&fifo, rx[0], tx[1], false) == AA_WPP_FIFO_OK);
    check("send partial", write(rx[1], incoming, 3u) == 3);
    check("partial times out", aa_wpp_fifo_read_packet(&fifo, 0, &id, body, sizeof body,
                                                        &body_len) == AA_WPP_FIFO_TIMEOUT);
    check("send rest", write(rx[1], incoming + 3u, sizeof incoming - 3u) ==
                             (ssize_t)(sizeof incoming - 3u));
    check("read complete", aa_wpp_fifo_read_packet(&fifo, 100, &id, body, sizeof body,
                                                     &body_len) == AA_WPP_FIFO_OK &&
                                 id == AA_BTBOOT_MSG_START_RESPONSE && body_len == 2u &&
                                 body[0] == 0x18u && body[1] == 0u);
    check("write packet", aa_wpp_fifo_write_packet(&fifo, AA_BTBOOT_MSG_INFO_REQUEST, NULL,
                                                     0u, 100) == AA_WPP_FIFO_OK);
    const ssize_t sent = read(tx[0], outgoing, sizeof outgoing);
    check("written wire bytes", sent == 4 && memcmp(outgoing, (const uint8_t[]){0,0,0,2},4u)==0);
    aa_wpp_fifo_close(&fifo);
    check("caller rx remains open", fcntl(rx[0], F_GETFD) >= 0);
    check("caller tx remains open", fcntl(tx[1], F_GETFD) >= 0);
    close(rx[0]); close(rx[1]); close(tx[0]); close(tx[1]);
}

static void test_named_fifo_open(void)
{
    char dir[] = "/tmp/aa-wpp-fifo-test.XXXXXX";
    if (mkdtemp(dir) == NULL) { check("mkdtemp", false); return; }
    char rx_path[256], tx_path[256];
    (void)snprintf(rx_path, sizeof rx_path, "%s/rx", dir);
    (void)snprintf(tx_path, sizeof tx_path, "%s/tx", dir);
    check("mkfifo rx", mkfifo(rx_path, 0600) == 0);
    check("mkfifo tx", mkfifo(tx_path, 0600) == 0);
    const int peer_tx = open(tx_path, O_RDONLY | O_NONBLOCK);
    check("open peer TX reader", peer_tx >= 0);
    aa_wpp_fifo fifo;
    check("open fifo adapter", aa_wpp_fifo_open_paths(&fifo, rx_path, tx_path, false) ==
                                     AA_WPP_FIFO_OK);
    const int peer_rx = open(rx_path, O_WRONLY | O_NONBLOCK);
    check("open peer RX writer", peer_rx >= 0);
    const uint8_t connect_status[] = {0,2,0,6,0x08,0};
    check("peer writes", write(peer_rx, connect_status, sizeof connect_status) ==
                             (ssize_t)sizeof connect_status);
    uint16_t id = 0u; uint8_t body[8]; size_t body_len = 0u;
    check("fifo reads", aa_wpp_fifo_read_packet(&fifo, 100, &id, body, sizeof body, &body_len) ==
                            AA_WPP_FIFO_OK && id == AA_BTBOOT_MSG_CONNECT_STATUS && body_len == 2u);
    check("fifo writes", aa_wpp_fifo_write_packet(&fifo, AA_BTBOOT_MSG_INFO_REQUEST, NULL, 0u,
                                                    100) == AA_WPP_FIFO_OK);
    uint8_t outgoing[8];
    check("peer reads", read(peer_tx, outgoing, sizeof outgoing) == 4 &&
                           memcmp(outgoing, (const uint8_t[]){0,0,0,2},4u)==0);
    aa_wpp_fifo_close(&fifo);
    close(peer_rx); close(peer_tx); unlink(rx_path); unlink(tx_path); rmdir(dir);
}

int main(void)
{
    test_pipe_fragment_and_write();
    test_named_fifo_open();
    if (failures != 0) { fprintf(stderr, "%d failure(s)\n", failures); return 1; }
    puts("aa_wpp_fifo: all checks passed");
    return 0;
}
