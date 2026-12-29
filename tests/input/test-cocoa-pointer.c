/* ui/cocoa-pointer.h without a window. cc -Wall -Wextra -I QEMU/ui test-cocoa-pointer.c && ./a.out */
#include "cocoa-pointer.h"
#include <stdio.h>
#include <stdlib.h>
static int bad, checks;
#define OK(c) do { checks++; if (!(c)) { bad++; printf("line %d: %s\n", __LINE__, #c); } } while (0)
enum { W = 2560, H = 1600 };

/* A guest that accelerates like ChromeOS might, clamps, and reports its position late. */
typedef struct { double x, y, accel; int hot; } Guest;
static void move(Guest *g, double dx, double dy) {
    double k = 1 + g->accel * hypot(dx, dy) / 20; if (k > 4) k = 4;
    g->x = fmin(fmax(g->x + dx * k, 0), W - 1); g->y = fmin(fmax(g->y + dy * k, 0), H - 1);
}
static Edge drag(Guest *g, double dx, double dy, bool can, int n, double *t, int *steps) {
    EdgeTracker e = {0}; int rx = g->x - g->hot, ry = g->y - g->hot;
    for (int i = 0; i < n; i++) {
        *t += 1 / 120.0; Edge r = edge_push(&e, dx, dy, rx, ry, W, H, can, *t); if (steps) *steps = i;
        if (r) return r;
        move(g, dx, dy); if (i % 2) { rx = g->x - g->hot; ry = g->y - g->hot; }   /* 60 positions a second */
    }
    return EDGE_NONE;
}
static void edges(void) {
    double t = 0; int n;
    for (int hot = 0; hot <= 20; hot += 10) for (int a = 0; a < 3; a++) {
        Guest g = { 1200, 800, a, hot };
        OK(drag(&g, -9, 1, true, 500, &t, &n) == EDGE_LEFT); OK(g.x == 0);
        g = (Guest) { 1200, 800, a, hot }; OK(drag(&g, 9, -1, true, 500, &t, 0) == EDGE_RIGHT); OK(g.x == W - 1);
        g = (Guest) { 1200, 800, a, hot }; OK(drag(&g, 1, -9, true, 500, &t, 0) == EDGE_TOP);
        g = (Guest) { 1200, 800, a, hot }; OK(drag(&g, 1, 9, true, 500, &t, 0) == EDGE_BOTTOM);
    }
    Guest g = { 300, 800, 0, 0 }; OK(drag(&g, -9, 0, false, 500, &t, 0) == EDGE_NONE);     /* a game, a drag, full screen */
    g = (Guest) { 30, 800, 0, 0 }; OK(drag(&g, 0.2, 5, true, 60, &t, 0) == EDGE_NONE);      /* along the edge */
    g = (Guest) { 0, 800, 0, 0 }; OK(drag(&g, -2, 0, true, 8, &t, 0) == EDGE_NONE);         /* a light touch */
    g = (Guest) { 40, 800, 0, 0 }; OK(drag(&g, -0.5, 0, true, 60, &t, 0) == EDGE_NONE);     /* near it, still moving */
}
static void steering(void) {
    for (int a = 0; a < 3; a++) for (int k = 0; k < 20; k++) {
        srand(k); Guest g = { rand() % W, rand() % H, a, 0 }; double tx = rand() % W, ty = rand() % H, t = 0; Steer s; int dx, dy;
        steer_start(&s, tx, ty, t);
        while (steer_next(&s, g.x, g.y, t, &dx, &dy)) { move(&g, dx, dy); t += 1 / 60.0; }
        OK(!s.on); if (hypot(g.x - tx, g.y - ty) > 40) { bad++; printf("accel %d seed %d: ended %.0f away\n", a, k, hypot(g.x - tx, g.y - ty)); }
    }
    Steer s = {0}; int d; OK(!steer_next(&s, 1, 1, 0, &d, &d));
}
static char out[4096];
static void emit(void *o, PadAction a, int slot, float x, float y) { (void)o; (void)x; (void)y; sprintf(out + strlen(out), "%c%d ", "DMU"[a], slot); }
static const char *pad(Pad *p, int n, ...) {
    PadTouch t[8]; __builtin_va_list v; __builtin_va_start(v, n); out[0] = 0;
    for (int i = 0; i < n; i++) { t[i].id = __builtin_va_arg(v, int); t[i].x = __builtin_va_arg(v, double); t[i].y = __builtin_va_arg(v, double); }
    if (pad_update(p, t, n, emit, NULL)) strcat(out, "."); return out;
}
#define IS(want, ...) do { const char *g = pad(__VA_ARGS__); checks++; if (strcmp(g, want)) { bad++; printf("line %d: '%s' instead of '%s'\n", __LINE__, g, want); } } while (0)
static void touches(void) {
    Pad p = {0};
    IS("", &p, 1, 7, .5, .5); IS("", &p, 1, 7, .9, .5);                                      /* one finger: the Mac's */
    IS("", &p, 2, 7, .5, .5, 8, .6, .5); IS("", &p, 2, 7, .505, .5, 8, .6, .5); IS("", &p, 0);  /* two-finger tap */
    IS("", &p, 2, 7, .5, .5, 8, .6, .5); IS("D0 D1 .", &p, 2, 7, .5, .52, 8, .6, .52); IS("M0 M1 .", &p, 2, 7, .5, .6, 8, .6, .6);
    IS("M0 M1 D2 .", &p, 3, 7, .5, .6, 8, .6, .6, 9, .7, .6);                                /* a third one joins */
    IS("U0 M1 M2 .", &p, 2, 8, .6, .6, 9, .7, .6); IS("M1 M2 D0 .", &p, 3, 8, .6, .6, 9, .7, .6, 7, .1, .1);
    IS("U0 U1 U2 .", &p, 1, 9, .7, .6); IS("", &p, 1, 9, .2, .6); IS("", &p, 0);             /* the last one doesn't move the cursor */
    IS("", &p, 6, 1, .1, .1, 2, .2, .1, 3, .3, .1, 4, .4, .1, 5, .5, .1, 6, .6, .1);         /* too many: no overflow */
    IS("D0 D1 D2 D3 D4 .", &p, 6, 1, .1, .2, 2, .2, .2, 3, .3, .2, 4, .4, .2, 5, .5, .2, 6, .6, .2);
}
int main(void) { edges(); steering(); touches(); printf("%d checks, %d failed\n", checks, bad); return bad != 0; }
