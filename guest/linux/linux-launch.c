/* linux-launch: opens the Linux app that was clicked while Linux was still starting.
 *
 * Chrome 158 starts Linux and then at once asks vm_cicerone to open the app. Without a container ("baguette"), Linux can only do that some seconds later, when
 * garcon has reported. vm_cicerone answers "Requested container does not exist", Chrome doesn't ask again, and the app's icon stays busy.
 * This watches these requests on the system bus. One that failed for this reason is sent again, unchanged, when vm_cicerone says that Linux is ready.
 * It listens as root, which the bus requires, and then becomes chronos, the user that Chrome runs as. */
#define _GNU_SOURCE
#include "../mac-video/dbus_min.h"
#include <grp.h>
#include <pwd.h>
#include <stdlib.h>
#include <string.h>
#include <sys/prctl.h>
#include <syslog.h>
#include <time.h>
#include <unistd.h>
#define NAME "org.chromium.VmCicerone"
#define PATH "/org/chromium/VmCicerone"
#define LAUNCH "LaunchContainerApplication"
#define BUS "unix:path=/run/dbus/system_bus_socket"
enum { MAX = 8, KEEP = 120 /* seconds; after that nobody expects the app any more */, TRIES = 5 };

static struct request { DBusMessage *msg; char from[32]; uint32_t serial; int lost; double until; } req[MAX];
static double now(void) { struct timespec t; clock_gettime(CLOCK_MONOTONIC, &t); return t.tv_sec + t.tv_nsec / 1e9; }
static void drop(struct request *r) { if (r->msg) dbus_message_unref(r->msg); memset(r, 0, sizeof *r); }

static int bytes(DBusMessage *m, const uint8_t **p, int *n) { return dbus_message_get_args(m, NULL, DBUS_TYPE_ARRAY, DBUS_TYPE_BYTE, p, n, DBUS_TYPE_INVALID); }
static int same(DBusMessage *a, DBusMessage *b) {
    const uint8_t *p, *q; int n, k; return bytes(a, &p, &n) && bytes(b, &q, &k) && n == k && !memcmp(p, q, n);
}
/* Whether the answer says that Linux isn't ready. The answer is a protobuf with the reason as text; no need to take it apart. */
static int not_ready(DBusMessage *m) {
    const uint8_t *p; int n;
    return dbus_message_get_type(m) == DBUS_MESSAGE_TYPE_METHOD_RETURN && bytes(m, &p, &n) &&
           (memmem(p, n, "container does not exist", 24) || memmem(p, n, "channel not connected", 21));
}

static DBusConnection *connect_bus(void) {
    DBusError e; dbus_error_init(&e); DBusConnection *c = dbus_connection_open_private(BUS, &e);
    if (!c || !dbus_bus_register(c, &e)) { syslog(LOG_ERR, "bus: %s", e.message); exit(1); }
    dbus_connection_set_exit_on_disconnect(c, 0); return c;
}

static void clicked(DBusMessage *m) {
    struct request *r = NULL; const char *from = dbus_message_get_sender(m);
    if (!from || strlen(from) >= sizeof r->from) return;
    for (int i = 0; i < MAX; i++) { if (req[i].msg && now() > req[i].until) drop(&req[i]); if (!req[i].msg && !r) r = &req[i]; }
    if (!r) return;
    r->msg = m; dbus_message_ref(m); strcpy(r->from, from); r->serial = dbus_message_get_serial(m); r->until = now() + KEEP;
}
static void answered(DBusMessage *m) {
    const char *to = dbus_message_get_destination(m);
    for (int i = 0; i < MAX; i++) {
        struct request *r = &req[i]; if (!r->msg || r->lost || !to || strcmp(to, r->from) || dbus_message_get_reply_serial(m) != r->serial) continue;
        for (int k = 0; k < MAX; k++) if (k != i && req[k].lost && same(req[k].msg, r->msg)) drop(&req[k]); // clicked again: open it once
        if (not_ready(m)) { r->lost = 1; syslog(LOG_INFO, "Linux isn't ready for an app yet; waiting"); } else drop(r);
        return;
    }
}
static void ready(DBusConnection *c) {
    for (int i = 0; i < MAX; i++) {
        struct request *r = &req[i]; if (!r->lost) continue;
        if (now() > r->until) { drop(r); continue; }
        int again = 1;
        for (int t = 0; t < TRIES && again; t++) {
            usleep(t ? 1000000 : 200000);
            const uint8_t *p; int n; DBusMessage *m = dbus_message_new_method_call(NAME, PATH, NAME, LAUNCH), *a = NULL;
            if (m && bytes(r->msg, &p, &n) && dbus_message_append_args(m, DBUS_TYPE_ARRAY, DBUS_TYPE_BYTE, &p, n, DBUS_TYPE_INVALID))
                a = dbus_connection_send_with_reply_and_block(c, m, 30000, NULL);
            again = a && not_ready(a); // with any other error the app may have been opened, so don't risk a second one
            syslog(LOG_INFO, "sent the request again: %s", !a ? "no answer" : again ? "still not ready" : "answered");
            if (a) dbus_message_unref(a);
            if (m) dbus_message_unref(m);
        }
        drop(r);
    }
}

int main(void) {
    openlog("linux-launch", LOG_PID, LOG_DAEMON);
    DBusConnection *mon = connect_bus(); DBusError e; dbus_error_init(&e);
    const char *rules[] = {"type='method_call',interface='" NAME "',member='" LAUNCH "'", "type='method_return',sender='" NAME "'",
                           "type='signal',interface='" NAME "',member='ContainerStarted'"}, **rp = rules;
    uint32_t flags = 0;
    DBusMessage *m = dbus_message_new_method_call("org.freedesktop.DBus", "/org/freedesktop/DBus", "org.freedesktop.DBus.Monitoring", "BecomeMonitor"), *a;
    dbus_message_append_args(m, DBUS_TYPE_ARRAY, DBUS_TYPE_STRING, &rp, 3, DBUS_TYPE_UINT32, &flags, DBUS_TYPE_INVALID);
    if (!(a = dbus_connection_send_with_reply_and_block(mon, m, 10000, &e))) { syslog(LOG_ERR, "can't listen: %s", e.message); return 1; }
    dbus_message_unref(a); dbus_message_unref(m);

    struct passwd *u = getpwnam("chronos");
    if (!u || setgroups(0, NULL) || setresgid(u->pw_gid, u->pw_gid, u->pw_gid) || setresuid(u->pw_uid, u->pw_uid, u->pw_uid) || prctl(PR_SET_NO_NEW_PRIVS, 1, 0, 0, 0)) {
        syslog(LOG_ERR, "can't become chronos"); return 1; }
    DBusConnection *c = connect_bus(); const char *me = dbus_bus_get_unique_name(c);

    while (dbus_connection_read_write(mon, -1)) {
        while ((m = dbus_connection_pop_message(mon))) {
            const char *from = dbus_message_get_sender(m);
            if (dbus_message_is_method_call(m, NAME, LAUNCH)) { if (!from || strcmp(from, me)) clicked(m); }
            else if (dbus_message_is_signal(m, NAME, "ContainerStarted")) ready(c);
            else if (dbus_message_get_type(m) == DBUS_MESSAGE_TYPE_METHOD_RETURN) answered(m);
            dbus_message_unref(m);
        }
        dbus_connection_read_write(c, 0); while ((m = dbus_connection_pop_message(c))) dbus_message_unref(m); // what the bus tells everyone
    }
    return 1; // the bus is gone; init starts this again
}
