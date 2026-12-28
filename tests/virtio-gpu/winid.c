/* Prints the window number of a process's largest on-screen normal window. */
#include <ApplicationServices/ApplicationServices.h>
int main(int c, char **v)
{
    int pid = atoi(v[1]), best = 0;
    double area = 0;
    CFArrayRef l = CGWindowListCopyWindowInfo(kCGWindowListOptionOnScreenOnly, kCGNullWindowID);
    for (CFIndex i = 0; i < CFArrayGetCount(l); i++) {
        CFDictionaryRef d = CFArrayGetValueAtIndex(l, i);
        int p, n, layer; CGRect r;
        CFNumberGetValue(CFDictionaryGetValue(d, kCGWindowOwnerPID), kCFNumberIntType, &p);
        CFNumberGetValue(CFDictionaryGetValue(d, kCGWindowNumber), kCFNumberIntType, &n);
        CFNumberGetValue(CFDictionaryGetValue(d, kCGWindowLayer), kCFNumberIntType, &layer);
        CGRectMakeWithDictionaryRepresentation(CFDictionaryGetValue(d, kCGWindowBounds), &r);
        if (p == pid && layer == 0 && r.size.width * r.size.height > area) {
            area = r.size.width * r.size.height;
            best = n;
        }
    }
    printf("%d\n", best);
    return !best;
}
