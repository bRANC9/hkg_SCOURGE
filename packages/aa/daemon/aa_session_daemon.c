/* SPDX-FileCopyrightText: 2026 The SCOURGE Project contributors
 * SPDX-License-Identifier: AGPL-3.0-only
 *
 * Opt-in AA wireless session runner. The default listener is loopback-only;
 * callers must explicitly select the AP address and provide externally
 * provisioned TLS trust and head-unit identity files to accept a phone.
 * This binary is host-tested only and is not part of the compose installer.
 */
#include <errno.h>
#include <signal.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

#include "../src/aa_session.h"
#include "../src/aa_vehicle_profile.h"
#include "../src/aa_vehicle_status.h"
#include "../transport/aa_tcp.h"
#include "../transport/aa_tls_openssl.h"

#define AA_SESSION_DAEMON_DEFAULT_PORT 5288u
#define AA_SESSION_DAEMON_ACCEPT_TIMEOUT_MS 500
#define AA_SESSION_DAEMON_IO_TICK_MS 1000
#define AA_SESSION_DAEMON_STATUS_MAX 4096u

typedef struct {
    const char *bind_address;
    const char *ca_file;
    const char *client_cert_file;
    const char *client_key_file;
    const char *peer_name;
    const char *vehicle_status_path;
    const char *vehicle_profile_id;
    bool vehicle_profile_verified;
    bool aasdk_compat;
    uint16_t port;
} daemon_config;

typedef struct {
    aa_session *session;
    const char *status_path;
    const char *profile_id;
    bool profile_verified;
} vehicle_refresh_context;

static volatile sig_atomic_t g_stop;

static void on_signal(int signum)
{
    (void)signum;
    g_stop = 1;
}


static bool vehicle_equal(const aa_sensor_vehicle *left, const aa_sensor_vehicle *right)
{
    return left->valid == right->valid && left->soc_permille == right->soc_permille &&
           left->capacity_wh == right->capacity_wh && left->range_m == right->range_m &&
           left->max_charge_power_w == right->max_charge_power_w &&
           left->max_discharge_power_w == right->max_discharge_power_w &&
           left->regen_capable == right->regen_capable;
}

static void refresh_vehicle(void *opaque)
{
    vehicle_refresh_context *context = opaque;
    if (context == NULL || context->session == NULL || context->status_path == NULL)
        return;

    aa_sensor_vehicle next;
    memset(&next, 0, sizeof next);
    if (aa_vehicle_profile_ev_allowed(context->profile_id, context->profile_verified)) {
        char json[AA_SESSION_DAEMON_STATUS_MAX];
        size_t len = 0u;
        bool read_ok = false;
        FILE *file = fopen(context->status_path, "rb");
        if (file != NULL) {
            len = fread(json, 1u, sizeof json - 1u, file);
            const int extra = fgetc(file);
            read_ok = !ferror(file) && extra == EOF;
            (void)fclose(file);
        }
        if (read_ok && len != 0u) {
            aa_vehicle_status parsed;
            if (aa_vehicle_status_parse(json, len, &parsed) == AA_VEHICLE_STATUS_OK) {
                const aa_vehicle_profile *profile = aa_vehicle_profile_find(context->profile_id);
                (void)aa_vehicle_status_to_vehicle_fb(&parsed,
                                                      profile != NULL ? profile->pack_capacity_wh : 0u,
                                                      &next);
            }
        }
    }
      if (!vehicle_equal(&context->session->vehicle, &next))
        (void)aa_session_set_vehicle(context->session, &next);
}

static bool parse_port(const char *text, uint16_t *port)
{
    if (text == NULL || text[0] == '\0' || port == NULL)
        return false;
    char *end = NULL;
    errno = 0;
    const unsigned long value = strtoul(text, &end, 10);
    if (errno != 0 || end == text || *end != '\0' || value > 65535ul)
        return false;
    *port = (uint16_t)value;
    return true;
}

static void usage(FILE *stream, const char *program)
{
    (void)fprintf(stream,
                  "usage: %s --cert FILE --key FILE [--ca FILE --peer-name DNS] "
                  "[--aasdk-compat] [--bind IPv4] [--port N] [--vehicle-status FILE]\n"
                  "[--vehicle-profile ioniq5-2021-lr-rwd --profile-verified]\n"
                  "default TLS policy verifies CA/name; --aasdk-compat disables phone-certificate verification.\n"
                  "no verified profile means no EV data; default bind is 127.0.0.1.\n",
                  program);
}

static bool parse_args(int argc, char **argv, daemon_config *config)
{
    config->bind_address = "127.0.0.1";
    config->ca_file = NULL;
    config->client_cert_file = NULL;
    config->client_key_file = NULL;
    config->peer_name = NULL;
    config->vehicle_status_path = "/rw_data/battery/status.json";
    config->vehicle_profile_id = NULL;
    config->vehicle_profile_verified = false;
    config->aasdk_compat = false;
    config->port = (uint16_t)AA_SESSION_DAEMON_DEFAULT_PORT;

    for (int i = 1; i < argc; i++) {
        const char *option = argv[i];
        if (strcmp(option, "--profile-verified") == 0) {
            config->vehicle_profile_verified = true;
            continue;
        }
        if (strcmp(option, "--aasdk-compat") == 0) {
            config->aasdk_compat = true;
            continue;
        }
        if (i + 1 >= argc)
            return false;
        const char *value = argv[++i];
        if (strcmp(option, "--bind") == 0)
            config->bind_address = value;
        else if (strcmp(option, "--port") == 0) {
            if (!parse_port(value, &config->port))
                return false;
        } else if (strcmp(option, "--ca") == 0)
            config->ca_file = value;
        else if (strcmp(option, "--cert") == 0)
            config->client_cert_file = value;
        else if (strcmp(option, "--key") == 0)
            config->client_key_file = value;
        else if (strcmp(option, "--peer-name") == 0)
            config->peer_name = value;
        else if (strcmp(option, "--vehicle-status") == 0)
            config->vehicle_status_path = value;
        else if (strcmp(option, "--vehicle-profile") == 0)
            config->vehicle_profile_id = value;
        else
            return false;
    }
    if (config->client_cert_file == NULL || config->client_key_file == NULL)
        return false;
    return config->aasdk_compat ||
           (config->ca_file != NULL && config->peer_name != NULL);
}

int main(int argc, char **argv)
{
    daemon_config config;
    for (int i = 1; i < argc; i++) {
        if (strcmp(argv[i], "--help") == 0) {
            usage(stdout, argv[0]);
            return 0;
        }
    }
    if (!parse_args(argc, argv, &config)) {
        usage(stderr, argv[0]);
        return 2;
    }

    signal(SIGINT, on_signal);
    signal(SIGTERM, on_signal);
    (void)signal(SIGPIPE, SIG_IGN);
    (void)setvbuf(stdout, NULL, _IONBF, 0);

    aa_tls_openssl tls_state;
    memset(&tls_state, 0, sizeof tls_state);
    const aa_tls_openssl_config tls_config = {
        .ca_file = config.ca_file,
        .client_cert_file = config.client_cert_file,
        .client_key_file = config.client_key_file,
        .peer_name = config.peer_name,
        .peer_policy = config.aasdk_compat ? AA_TLS_PEER_AASDK_COMPAT
                                          : AA_TLS_PEER_VERIFY_STRICT,
    };
    if (aa_tls_openssl_init(&tls_state, &tls_config) != AA_TLS_OK) {
        (void)fprintf(stderr, "aa_sessiond: TLS configuration rejected\n");
        return 1;
    }

    aa_tcp_listener listener;
    if (aa_tcp_open(&listener, config.bind_address, config.port) != AA_TCP_OK) {
        (void)fprintf(stderr, "aa_sessiond: listener open failed\n");
        aa_tls_openssl_destroy(&tls_state);
        return 1;
    }
    (void)printf("port=%u\n", (unsigned)listener.port);

    static aa_session session;
    aa_session_out started;
    int exit_code = 0;
    while (!g_stop) {
        const aa_session_status reset =
            aa_session_reset(&session, aa_tls_openssl_provider(&tls_state), 1u, 0u);
        if (reset != AA_SESSION_OK) {
            (void)fprintf(stderr, "aa_sessiond: session reset failed (%s)\n",
                          aa_session_status_name(reset));
            exit_code = 1;
            break;
        }
        if (aa_session_start(&session, &started) != AA_SESSION_OK) {
            (void)fprintf(stderr, "aa_sessiond: could not queue version request\n");
            exit_code = 1;
            break;
        }

        vehicle_refresh_context refresh = {
            .session = &session,
            .status_path = config.vehicle_status_path,
              .profile_id = config.vehicle_profile_id,
              .profile_verified = config.vehicle_profile_verified,
          };
          refresh_vehicle(&refresh);
          const aa_tcp_status served = aa_tcp_serve_with_tick(
            &listener, &session, AA_SESSION_DAEMON_ACCEPT_TIMEOUT_MS,
            AA_SESSION_DAEMON_IO_TICK_MS, refresh_vehicle, &refresh);
        if (served == AA_TCP_ERR_TIMEOUT)
            continue;
        (void)printf("session=%s state=%s pending=%zu\n", aa_tcp_status_name(served),
                     aa_session_state_name(session.state), aa_session_pending(&session));
        if (served == AA_TCP_ERR_ARGUMENT) {
            exit_code = 1;
            break;
        }
    }

    aa_tcp_close(&listener);
    aa_tls_openssl_destroy(&tls_state);
    return exit_code;
}
