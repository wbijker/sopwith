#include "game.h"

/* ---------- full screen ----------
   Full screen is a window without a frame, the size of the display. Left to itself on a Mac it
   is kept below the menu bar: pushed down by the bar's height, so the strip along the top (the
   one the notch sits in) stays uncovered and as much is lost off the bottom. So there the window
   is put over the whole display by hand and lifted above the menu bar, for as long as the game
   is the program in front. */

static bool full, lifted;

#ifdef __APPLE__
#include <CoreGraphics/CoreGraphics.h>
#include <objc/message.h>
#include <objc/runtime.h>

#if defined(__x86_64__)
#define SEND_RECT objc_msgSend_stret    /* how a rectangle comes back from a message on Intel */
#else
#define SEND_RECT objc_msgSend
#endif
#define ABOVE_MENU_BAR 25               /* NSMainMenuWindowLevel + 1 */

static void Lift(bool up) {
    id win = (id)GetWindowHandle();
    if (!win) return;
    ((void (*)(id, SEL, long))objc_msgSend)(win, sel_registerName("setLevel:"), up ? ABOVE_MENU_BAR : 0);
    id scr = ((id (*)(id, SEL))objc_msgSend)(win, sel_registerName("screen"));
    if (!up || !scr) return;
    CGRect all = ((CGRect (*)(id, SEL))SEND_RECT)(scr, sel_registerName("frame"));
    ((void (*)(id, SEL, CGRect, BOOL))objc_msgSend)(win, sel_registerName("setFrame:display:"), all, YES);
}
#else
static void Lift(bool up) { (void)up; }
#endif

void screen_toggle(void) {
    ToggleBorderlessWindowed();
    full = !full;
    lifted = false;
}

/* Once a frame: over everything while the game is in front, out of the way when it is not. */
void screen_tend(void) {
    bool want = full && IsWindowFocused();
    if (want == lifted) return;
    lifted = want;
    if (full) Lift(want);
}
