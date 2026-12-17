/*
 * ftl_stubs.c - libraries the guest links against but barely uses.
 *
 *  - libSDL2-2.0.so.0: Hyperspace only calls SDL_ShowSimpleMessageBox (for
 *    fatal errors); the message goes to the log and to the launcher.
 *  - libxcb / libXau / libXdmcp: pulled in by Box64's libX11 wrapper as
 *    dependencies; nothing is called.
 */
#include <stdint.h>
#include <string.h>

#include "ftl_x11.h"

#define EXPORT __attribute__((visibility("default")))

typedef void (*ftl_message_cb)(const char* title, const char* message);
static ftl_message_cb g_message_cb;

EXPORT void ftl_set_message_callback(ftl_message_cb cb) { g_message_cb = cb; }

EXPORT int SDL_ShowSimpleMessageBox(uint32_t flags, const char* title, const char* message, void* window)
{
    (void)flags; (void)window;
    ftl_log("MessageBox: %s: %s", title ? title : "", message ? message : "");
    if (g_message_cb)
        g_message_cb(title ? title : "", message ? message : "");
    return 0;
}

typedef struct { uint8_t major, minor, patch; } SDL_version;
EXPORT void SDL_GetVersion(SDL_version* v)
{
    if (v) { v->major = 2; v->minor = 30; v->patch = 0; }
}
EXPORT int SDL_Init(uint32_t flags) { (void)flags; return 0; }
EXPORT void SDL_Quit(void) {}
EXPORT const char* SDL_GetError(void) { return ""; }

/* marker so the xcb/Xau/Xdmcp names resolve to a real library */
EXPORT int ftl_xcb_stub = 0;
