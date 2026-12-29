/* The few declarations needed from libdbus-1's stable ABI, so that its headers aren't. */
#pragma once
#include <stdint.h>
typedef struct DBusConnection DBusConnection; typedef struct DBusMessage DBusMessage;
typedef struct { const char *name, *message; unsigned bits; void *pad; } DBusError;
typedef uint32_t dbus_bool_t;
typedef enum { DBUS_HANDLER_RESULT_HANDLED, DBUS_HANDLER_RESULT_NOT_YET_HANDLED, DBUS_HANDLER_RESULT_NEED_MEMORY } DBusHandlerResult;
typedef struct { void (*unregister)(DBusConnection *, void *); DBusHandlerResult (*message)(DBusConnection *, DBusMessage *, void *); void *pad[4]; } DBusObjectPathVTable;
#define DBUS_TYPE_UINT32 'u'
#define DBUS_TYPE_UNIX_FD 'h'
#define DBUS_TYPE_INVALID 0
#define DBUS_NAME_FLAG_DO_NOT_QUEUE 4
#define DBUS_REQUEST_NAME_REPLY_PRIMARY_OWNER 1
void dbus_error_init(DBusError *); void dbus_error_free(DBusError *);
DBusConnection *dbus_connection_open_private(const char *, DBusError *);
dbus_bool_t dbus_bus_register(DBusConnection *, DBusError *);
int dbus_bus_request_name(DBusConnection *, const char *, unsigned, DBusError *);
void dbus_connection_set_exit_on_disconnect(DBusConnection *, dbus_bool_t);
void dbus_connection_close(DBusConnection *); void dbus_connection_unref(DBusConnection *);
void dbus_connection_flush(DBusConnection *);
dbus_bool_t dbus_connection_get_unix_fd(DBusConnection *, int *);
dbus_bool_t dbus_connection_read_write(DBusConnection *, int); int dbus_connection_dispatch(DBusConnection *);
dbus_bool_t dbus_connection_get_is_connected(DBusConnection *);
dbus_bool_t dbus_connection_send(DBusConnection *, DBusMessage *, uint32_t *);
DBusMessage *dbus_connection_send_with_reply_and_block(DBusConnection *, DBusMessage *, int, DBusError *);
dbus_bool_t dbus_connection_register_object_path(DBusConnection *, const char *, const DBusObjectPathVTable *, void *);
DBusMessage *dbus_message_new_method_call(const char *, const char *, const char *, const char *);
DBusMessage *dbus_message_new_method_return(DBusMessage *); DBusMessage *dbus_message_new_error(DBusMessage *, const char *, const char *);
dbus_bool_t dbus_message_is_method_call(DBusMessage *, const char *, const char *);
dbus_bool_t dbus_message_append_args(DBusMessage *, int, ...); dbus_bool_t dbus_message_get_args(DBusMessage *, DBusError *, int, ...);
void dbus_message_unref(DBusMessage *);
#define DBUS_TYPE_ARRAY 'a'
#define DBUS_TYPE_BYTE 'y'
#define DBUS_TYPE_STRING 's'
#define DBUS_MESSAGE_TYPE_METHOD_CALL 1
#define DBUS_MESSAGE_TYPE_METHOD_RETURN 2
DBusMessage *dbus_connection_pop_message(DBusConnection *); const char *dbus_bus_get_unique_name(DBusConnection *);
DBusMessage *dbus_message_new_signal(const char *, const char *, const char *);
dbus_bool_t dbus_message_is_signal(DBusMessage *, const char *, const char *);
int dbus_message_get_type(DBusMessage *); const char *dbus_message_get_sender(DBusMessage *); const char *dbus_message_get_destination(DBusMessage *);
uint32_t dbus_message_get_serial(DBusMessage *); uint32_t dbus_message_get_reply_serial(DBusMessage *);
DBusMessage *dbus_message_ref(DBusMessage *);
