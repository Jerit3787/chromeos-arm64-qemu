/* Chrome asks vm_cicerone to open a Linux app before Linux can do that, gets "Requested container does not exist", and doesn't ask again. linux-launch
 * must repeat the request when Linux is ready. This plays vm_cicerone and Chrome. Run it as root in ChromeOS, not signed in: `stop vm_cicerone` first.
 * Usage: lost-launch   (exit 0 = pass) */
#define _GNU_SOURCE
#include "../../guest/mac-video/dbus_min.h"
#include <grp.h>
#include <pwd.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <unistd.h>
#define NAME "org.chromium.VmCicerone"
#define PATH "/org/chromium/VmCicerone"
static DBusConnection *svc, *chrome;
static const char *answers[16]; static int nanswers; // what the service says to each request in turn: 0 = opened, else why not
static struct { char body[64]; int n; } seen[32]; static int nseen;
static double now(void) { struct timespec t; clock_gettime(CLOCK_MONOTONIC, &t); return t.tv_sec + t.tv_nsec / 1e9; }

static DBusConnection *open_as(const char *user) { // the bus looks at who connects
    struct passwd *p = getpwnam(user); DBusError e; dbus_error_init(&e);
    if (!p || setresgid(p->pw_gid, p->pw_gid, 0) || setresuid(p->pw_uid, p->pw_uid, 0)) { printf("FAIL no user %s\n", user); exit(1); }
    DBusConnection *c = dbus_connection_open_private("unix:path=/run/dbus/system_bus_socket", &e);
    if (!c || !dbus_bus_register(c, &e)) { printf("FAIL bus: %s\n", e.message); exit(1); }
    if (setresuid(0, 0, 0) || setresgid(0, 0, 0)) exit(1);
    return c;
}
static void ask(const char *app) { // LaunchContainerApplicationRequest: vm, container, app
    char b[64]; int n = sprintf(b, "\n\7termina\22\7penguin\32%c%s", (int)strlen(app), app); const char *p = b;
    DBusMessage *m = dbus_message_new_method_call(NAME, PATH, NAME, "LaunchContainerApplication");
    dbus_message_append_args(m, DBUS_TYPE_ARRAY, DBUS_TYPE_BYTE, &p, n, DBUS_TYPE_INVALID);
    dbus_connection_send(chrome, m, NULL); dbus_connection_flush(chrome); dbus_message_unref(m);
}
static void ready(void) {
    const char *p = "\n\7termina\22\7penguin"; DBusMessage *m = dbus_message_new_signal(PATH, NAME, "ContainerStarted");
    dbus_message_append_args(m, DBUS_TYPE_ARRAY, DBUS_TYPE_BYTE, &p, 18, DBUS_TYPE_INVALID);
    dbus_connection_send(svc, m, NULL); dbus_connection_flush(svc); dbus_message_unref(m);
}
static void serve(double secs) {
    for (double end = now() + secs; now() < end;) {
        dbus_connection_read_write(svc, 20); DBusMessage *m;
        while ((m = dbus_connection_pop_message(svc))) {
            if (dbus_message_is_method_call(m, NAME, "LaunchContainerApplication") && nseen < 32) {
                const char *b; int n; dbus_message_get_args(m, NULL, DBUS_TYPE_ARRAY, DBUS_TYPE_BYTE, &b, &n, DBUS_TYPE_INVALID);
                const char *why = nseen < nanswers ? answers[nseen] : NULL; char r[128]; int k = why ? sprintf(r, "\22%c%s", (int)strlen(why), why) : sprintf(r, "\10\1");
                seen[nseen].n = n; memcpy(seen[nseen++].body, b, n < 64 ? n : 64);
                DBusMessage *a = dbus_message_new_method_return(m); const char *p = r;
                dbus_message_append_args(a, DBUS_TYPE_ARRAY, DBUS_TYPE_BYTE, &p, k, DBUS_TYPE_INVALID);
                dbus_connection_send(svc, a, NULL); dbus_connection_flush(svc); dbus_message_unref(a);
            }
            dbus_message_unref(m);
        }
        dbus_connection_read_write(chrome, 0); while ((m = dbus_connection_pop_message(chrome))) dbus_message_unref(m);
    }
}
static int bad;
static void result(const char *what, int want) {
    int same = 1; for (int i = 1; i < nseen; i++) same &= strstr(what, "two apps") || (seen[i].n == seen[0].n && !memcmp(seen[i].body, seen[0].body, seen[0].n));
    int ok = nseen == want && same; bad += !ok;
    printf("%s  %s: %d requests, expected %d%s\n", ok ? "ok  " : "FAIL", what, nseen, want, same ? "" : ", changed on the way"); nseen = nanswers = 0;
}
#define ANSWERS(...) do { const char *a_[] = {__VA_ARGS__}; nanswers = sizeof a_ / sizeof *a_; memcpy(answers, a_, sizeof a_); } while (0)
#define NONE "Requested container does not exist"

int main(void) {
    DBusError e; dbus_error_init(&e); svc = open_as("vm_cicerone"); chrome = open_as("chronos");
    if (dbus_bus_request_name(svc, NAME, DBUS_NAME_FLAG_DO_NOT_QUEUE, &e) != DBUS_REQUEST_NAME_REPLY_PRIMARY_OWNER) { printf("FAIL the real vm_cicerone is running\n"); return 1; }
    ANSWERS(NONE); ask("code"); serve(1); int early = nseen; ready(); serve(2); result("lost, then Linux is ready", 2);
    if (early != 1) { bad++; printf("FAIL  repeated before Linux was ready\n"); }
    ready(); serve(2); result("ready again: not opened twice", 0);
    ANSWERS(NULL); ask("code"); serve(.5); ready(); serve(2); result("opened at once: not repeated", 1);
    ANSWERS("Failed to launch application"); ask("code"); serve(.5); ready(); serve(2); result("another error: not repeated", 1);
    ANSWERS(NONE, "Garcon channel not connected after 5 seconds"); ask("code"); serve(.5); ready(); serve(4); result("not quite ready yet: once more", 3);
    ANSWERS(NONE, "Failed to launch application"); ask("code"); serve(.5); ready(); serve(4); result("fails the second time: given up", 2);
    ANSWERS(NONE, NONE); ask("code"); ask("vim"); serve(.5); ready(); serve(4); result("two apps, each once", 4);
    ANSWERS(NONE, NONE); ask("code"); ask("code"); serve(.5); ready(); serve(4); result("the same app clicked twice: opened once", 3);
    printf("%d failed\n", bad); return bad != 0;
}
