// SPDX-FileCopyrightText: 2026 The SCOURGE Project contributors
// SPDX-License-Identifier: AGPL-3.0-only
// Derived from luce by LocalPaperAI (GPL-3.0-or-later).
#ifndef DBUS_MIN_H
#define DBUS_MIN_H

/*
 * Minimal libdbus-1 ABI declarations for System D-Bus signal subscription
 * (verified against Gen5W_L target /usr/lib/libdbus-1.so.3.8.13, x86_64 LP64).
 */

#include <stdint.h>

typedef uint32_t dbus_bool_t;

typedef enum {
    DBUS_BUS_SESSION = 0,
    DBUS_BUS_SYSTEM  = 1,
    DBUS_BUS_STARTER = 2
} DBusBusType;

typedef struct DBusConnection DBusConnection;
typedef struct DBusMessage DBusMessage;

typedef struct {
    const char *name;
    const char *message;
    unsigned int dummy1 : 1;
    unsigned int dummy2 : 1;
    unsigned int dummy3 : 1;
    unsigned int dummy4 : 1;
    unsigned int dummy5 : 1;
    void *padding1;
} DBusError;

typedef struct {
    void *dummy1;
    void *dummy2;
    uint32_t dummy3;
    int dummy4;
    int dummy5;
    int dummy6;
    int dummy7;
    int dummy8;
    int dummy9;
    int dummy10;
    int dummy11;
    int pad1;
    void *pad2;
    void *pad3;
} DBusMessageIter;

#define DBUS_TYPE_INVALID ((int) '\0')
#define DBUS_TYPE_BYTE    ((int) 'y')
#define DBUS_TYPE_ARRAY   ((int) 'a')

void dbus_error_init(DBusError *error);
void dbus_error_free(DBusError *error);
dbus_bool_t dbus_error_is_set(const DBusError *error);

DBusConnection *dbus_bus_get(DBusBusType type, DBusError *error);
void dbus_bus_add_match(DBusConnection *connection, const char *rule, DBusError *error);
void dbus_connection_flush(DBusConnection *connection);
dbus_bool_t dbus_connection_read_write(DBusConnection *connection, int timeout_milliseconds);
DBusMessage *dbus_connection_pop_message(DBusConnection *connection);
void dbus_connection_unref(DBusConnection *connection);

dbus_bool_t dbus_message_is_signal(DBusMessage *message, const char *iface, const char *signal_name);
void dbus_message_unref(DBusMessage *message);

dbus_bool_t dbus_message_iter_init(DBusMessage *message, DBusMessageIter *iter);
int dbus_message_iter_get_arg_type(DBusMessageIter *iter);
int dbus_message_iter_get_element_type(DBusMessageIter *iter);
void dbus_message_iter_recurse(DBusMessageIter *iter, DBusMessageIter *sub);
void dbus_message_iter_get_fixed_array(DBusMessageIter *iter, void *value, int *n_elements);
void dbus_message_iter_get_basic(DBusMessageIter *iter, void *value);
dbus_bool_t dbus_message_iter_next(DBusMessageIter *iter);

#endif /* DBUS_MIN_H */
