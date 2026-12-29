/* capture_options() in ui/cocoa-pointer.h. cc -Wall -Wextra -I QEMU/ui -framework AppKit test-cocoa-capture.m && ./a.out */
#import <AppKit/AppKit.h>
#include "cocoa-pointer.h"
#include <stdio.h>
typedef NSApplicationPresentationOptions Opt;
static int bad, checks;
#define OK(c) do { checks++; if (!(c)) { bad++; printf("line %d: %s\n", __LINE__, #c); } } while (0)
enum { AUTODOCK = NSApplicationPresentationAutoHideDock, HIDEDOCK = NSApplicationPresentationHideDock, HIDEMENU = NSApplicationPresentationHideMenuBar,
       NOSWITCH = NSApplicationPresentationDisableProcessSwitching, FULL = NSApplicationPresentationFullScreen };
/* What AppKit refuses with an exception. */
static bool legal(Opt o) { return !((o & AUTODOCK) && (o & HIDEDOCK)) && (!(o & HIDEMENU) || (o & HIDEDOCK)) && (!(o & NOSWITCH) || (o & (HIDEDOCK | AUTODOCK))); }
int main(void) { @autoreleasepool {
    Opt window = 0, full = FULL | HIDEDOCK | HIDEMENU, states[] = { window, full };
    for (int i = 0; i < 2; i++) {
        Opt now = states[i], held = capture_options(now, true);
        OK(held & NOSWITCH); OK(legal(held)); OK((held & now) == now);           /* captured, taken by AppKit, full screen stays full screen */
        OK(capture_options(held, true) == held);                                 /* twice is once */
        OK(capture_options(held, false) == now); OK(capture_options(now, false) == now);
    }
    OK(capture_options(capture_options(window, true) & ~(Opt)AUTODOCK, false) == 0);
    [NSApplication sharedApplication];                                           /* the real one takes them */
    NSApp.presentationOptions = capture_options(NSApp.presentationOptions, true); OK(NSApp.presentationOptions == (AUTODOCK | NOSWITCH));
    NSApp.presentationOptions = capture_options(NSApp.presentationOptions, false); OK(NSApp.presentationOptions == 0);
    printf("%d checks, %d failed\n", checks, bad); return bad != 0;
} }
