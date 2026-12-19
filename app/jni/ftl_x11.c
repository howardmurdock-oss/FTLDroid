#define _GNU_SOURCE   /* process_vm_readv */
/*
 * ftl_x11.c - a single-client, in-process implementation of the subset of
 * Xlib that FTL's Linux build uses, backed by one Android window.
 *
 * There is no X server: the "display" is a struct in memory, windows are
 * bookkeeping entries, and input arrives from the launcher (touch, keys) as
 * synthesized X events in a thread-safe queue.
 */
#include <errno.h>
#include <pthread.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <unistd.h>
#include <sys/eventfd.h>
#include <android/log.h>

#include "ftl_x11.h"

#define EXPORT __attribute__((visibility("default")))

int ftl_trace = 0;

void ftl_log(const char* fmt, ...)
{
    va_list ap;
    va_start(ap, fmt);
    __android_log_vprint(ANDROID_LOG_INFO, "FTLDroid", fmt, ap);
    va_end(ap);
    va_start(ap, fmt);
    fprintf(stderr, "[ftl] ");
    vfprintf(stderr, fmt, ap);
    fputc('\n', stderr);
    va_end(ap);
}

#define TRACE(...) do { if (ftl_trace) ftl_log(__VA_ARGS__); } while (0)

/* -------------------------------------------------------------- globals */

#define ROOT_WINDOW   0x100
#define VISUAL_ID     0x21
#define FIRST_XID     0x200001

static pthread_mutex_t g_lock = PTHREAD_MUTEX_INITIALIZER;   /* state lock */
static pthread_mutex_t g_dpy_lock;                           /* XLockDisplay */
static pthread_once_t  g_once = PTHREAD_ONCE_INIT;

static ANativeWindow* g_native_window;
static int g_screen_w = 1280, g_screen_h = 720;
static ftl_resize_cb g_resize_cb;

static Visual g_visual;
static Depth  g_depth;
static Screen g_screen;
static Display* g_display;          /* first display opened */
static int g_event_fd = -1;

static XID g_next_xid = FIRST_XID;
static unsigned long g_serial = 1;

/* pointer / modifier state */
static int g_ptr_x, g_ptr_y;
static unsigned int g_state;        /* ShiftMask|ControlMask|Mod1Mask|ButtonNMask */

/* ----------------------------------------------------------------- windows */

typedef struct {
    Window id;
    Window parent;
    int x, y, w, h;
    long event_mask;
    int mapped;
    int in_use;
} ftl_window;

#define MAX_WINDOWS 64
static ftl_window g_windows[MAX_WINDOWS];
static Window g_main_win;           /* top-level window the game renders into */

static ftl_window* find_window(Window id)
{
    for (int i = 0; i < MAX_WINDOWS; ++i)
        if (g_windows[i].in_use && g_windows[i].id == id)
            return &g_windows[i];
    return NULL;
}

static XID new_xid(void)
{
    pthread_mutex_lock(&g_lock);
    XID id = g_next_xid++;
    pthread_mutex_unlock(&g_lock);
    return id;
}

static Time now_ms(void)
{
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (Time)ts.tv_sec * 1000 + ts.tv_nsec / 1000000;
}

/* ------------------------------------------------------------- event queue */

#define QUEUE_SIZE 1024
static XEvent g_queue[QUEUE_SIZE];
static int g_qhead, g_qcount;
static pthread_mutex_t g_qlock = PTHREAD_MUTEX_INITIALIZER;
static pthread_cond_t  g_qcond = PTHREAD_COND_INITIALIZER;

static void update_qlen_locked(void)
{
    if (g_display)
        g_display->qlen = g_qcount;
}

static void push_event(XEvent* ev)
{
    pthread_mutex_lock(&g_qlock);
    if (g_qcount == QUEUE_SIZE) {
        /* drop the oldest event rather than block the UI thread */
        g_qhead = (g_qhead + 1) % QUEUE_SIZE;
        g_qcount--;
    }
    ev->xany.serial = g_serial++;
    ev->xany.display = g_display;
    g_queue[(g_qhead + g_qcount) % QUEUE_SIZE] = *ev;
    g_qcount++;
    update_qlen_locked();
    pthread_cond_broadcast(&g_qcond);
    pthread_mutex_unlock(&g_qlock);
    if (g_event_fd >= 0) {
        uint64_t one = 1;
        (void)!write(g_event_fd, &one, sizeof(one));
    }
}

/* remove queue element at logical index i; g_qlock held */
static void remove_at_locked(int i, XEvent* out)
{
    int idx = (g_qhead + i) % QUEUE_SIZE;
    if (out)
        *out = g_queue[idx];
    for (int k = i; k > 0; --k)
        g_queue[(g_qhead + k) % QUEUE_SIZE] = g_queue[(g_qhead + k - 1) % QUEUE_SIZE];
    g_qhead = (g_qhead + 1) % QUEUE_SIZE;
    g_qcount--;
    update_qlen_locked();
    if (g_qcount == 0 && g_event_fd >= 0) {
        uint64_t v;
        (void)!read(g_event_fd, &v, sizeof(v));
    }
}

static long mask_for_type(int type)
{
    switch (type) {
    case KeyPress:         return KeyPressMask;
    case KeyRelease:       return KeyReleaseMask;
    case ButtonPress:      return ButtonPressMask;
    case ButtonRelease:    return ButtonReleaseMask;
    case MotionNotify:     return PointerMotionMask;
    case EnterNotify:      return EnterWindowMask;
    case LeaveNotify:      return LeaveWindowMask;
    case FocusIn:
    case FocusOut:         return FocusChangeMask;
    case Expose:           return ExposureMask;
    case VisibilityNotify: return VisibilityChangeMask;
    case MapNotify:
    case UnmapNotify:
    case ConfigureNotify:  return StructureNotifyMask;
    case PropertyNotify:   return PropertyChangeMask;
    }
    return 0;
}

/* --------------------------------------------------------------- keyboard */

typedef struct { KeySym lower, upper; } keysym_pair;
static keysym_pair g_keymap[256];   /* indexed by X keycode (evdev + 8) */

typedef struct { int android; int evdev; KeySym lower; KeySym upper; } key_entry;

static const key_entry g_keys[] = {
    /* letters: Android KEYCODE_A=29 .. KEYCODE_Z=54 */
    {29,30,'a','A'},{30,48,'b','B'},{31,46,'c','C'},{32,32,'d','D'},{33,18,'e','E'},
    {34,33,'f','F'},{35,34,'g','G'},{36,35,'h','H'},{37,23,'i','I'},{38,36,'j','J'},
    {39,37,'k','K'},{40,38,'l','L'},{41,50,'m','M'},{42,49,'n','N'},{43,24,'o','O'},
    {44,25,'p','P'},{45,16,'q','Q'},{46,19,'r','R'},{47,31,'s','S'},{48,20,'t','T'},
    {49,22,'u','U'},{50,47,'v','V'},{51,17,'w','W'},{52,45,'x','X'},{53,21,'y','Y'},
    {54,44,'z','Z'},
    /* digits: KEYCODE_0=7 .. KEYCODE_9=16 */
    {7,11,'0',')'},{8,2,'1','!'},{9,3,'2','@'},{10,4,'3','#'},{11,5,'4','$'},
    {12,6,'5','%'},{13,7,'6','^'},{14,8,'7','&'},{15,9,'8','*'},{16,10,'9','('},
    /* punctuation */
    {69,12,'-','_'},{70,13,'=','+'},{71,26,'[','{'},{72,27,']','}'},{73,43,'\\','|'},
    {74,39,';',':'},{75,40,'\'','"'},{68,41,'`','~'},{55,51,',','<'},{56,52,'.','>'},
    {76,53,'/','?'},{62,57,' ',' '},
    /* editing / navigation */
    {111,1,0xff1b,0xff1b},   /* ESCAPE -> Escape */
    {4,1,0xff1b,0xff1b},     /* BACK   -> Escape */
    {66,28,0xff0d,0xff0d},   /* ENTER  -> Return */
    {67,14,0xff08,0xff08},   /* DEL    -> BackSpace */
    {112,111,0xffff,0xffff}, /* FORWARD_DEL -> Delete */
    {61,15,0xff09,0xff09},   /* TAB */
    {19,103,0xff52,0xff52},  /* DPAD_UP -> Up */
    {20,108,0xff54,0xff54},  /* DPAD_DOWN -> Down */
    {21,105,0xff51,0xff51},  /* DPAD_LEFT -> Left */
    {22,106,0xff53,0xff53},  /* DPAD_RIGHT -> Right */
    {92,104,0xff55,0xff55},  /* PAGE_UP -> Prior */
    {93,109,0xff56,0xff56},  /* PAGE_DOWN -> Next */
    {122,102,0xff50,0xff50}, /* MOVE_HOME -> Home */
    {123,107,0xff57,0xff57}, /* MOVE_END -> End */
    {124,110,0xff63,0xff63}, /* INSERT */
    /* modifiers */
    {59,42,0xffe1,0xffe1},   /* SHIFT_LEFT */
    {60,54,0xffe2,0xffe2},   /* SHIFT_RIGHT */
    {113,29,0xffe3,0xffe3},  /* CTRL_LEFT */
    {114,97,0xffe4,0xffe4},  /* CTRL_RIGHT */
    {57,56,0xffe9,0xffe9},   /* ALT_LEFT */
    {58,100,0xffea,0xffea},  /* ALT_RIGHT */
    {115,58,0xffe5,0xffe5},  /* CAPS_LOCK */
    /* function keys: KEYCODE_F1=131 .. F12=142 */
    {131,59,0xffbe,0xffbe},{132,60,0xffbf,0xffbf},{133,61,0xffc0,0xffc0},
    {134,62,0xffc1,0xffc1},{135,63,0xffc2,0xffc2},{136,64,0xffc3,0xffc3},
    {137,65,0xffc4,0xffc4},{138,66,0xffc5,0xffc5},{139,67,0xffc6,0xffc6},
    {140,68,0xffc7,0xffc7},{141,87,0xffc8,0xffc8},{142,88,0xffc9,0xffc9},
    /* F15 has no Android keycode; the launcher sends it (private code
       FTL_KEY_TAP_MARK in GameActivity) to mark a finger tap for its
       Hyperspace touch script. */
    {0x10000,185,0xffcc,0xffcc},
};

static void init_keymap(void)
{
    for (size_t i = 0; i < sizeof(g_keys) / sizeof(g_keys[0]); ++i) {
        int kc = g_keys[i].evdev + 8;
        g_keymap[kc].lower = g_keys[i].lower;
        g_keymap[kc].upper = g_keys[i].upper;
    }
}

EXPORT int ftl_x11_keycode_from_android(int android_keycode)
{
    for (size_t i = 0; i < sizeof(g_keys) / sizeof(g_keys[0]); ++i)
        if (g_keys[i].android == android_keycode)
            return g_keys[i].evdev + 8;
    return 0;
}

static unsigned int modifier_bit(KeySym ks)
{
    switch (ks) {
    case 0xffe1: case 0xffe2: return ShiftMask;
    case 0xffe3: case 0xffe4: return ControlMask;
    case 0xffe9: case 0xffea: return Mod1Mask;
    }
    return 0;
}

static KeySym keysym_for(unsigned int keycode, unsigned int state)
{
    if (keycode > 255)
        return 0;
    keysym_pair p = g_keymap[keycode];
    return (state & ShiftMask) ? p.upper : p.lower;
}

static int keysym_to_char(KeySym ks, char* buf, int n)
{
    char c = 0;
    if (ks >= 0x20 && ks < 0x7f) c = (char)ks;
    else if (ks == 0xff0d) c = '\r';
    else if (ks == 0xff08) c = '\b';
    else if (ks == 0xff09) c = '\t';
    else if (ks == 0xff1b) c = 0x1b;
    else if (ks == 0xffff) c = 0x7f;
    if (!c || n < 1)
        return 0;
    buf[0] = c;
    if (n > 1) buf[1] = 0;
    return 1;
}

/* ------------------------------------------------------------------ atoms */

#define MAX_ATOMS 512
static char* g_atom_names[MAX_ATOMS];
static int g_atom_count;
#define FIRST_ATOM 69   /* after the X11 predefined atoms */

static Atom intern_atom(const char* name, int only_if_exists)
{
    pthread_mutex_lock(&g_lock);
    for (int i = 0; i < g_atom_count; ++i)
        if (!strcmp(g_atom_names[i], name)) {
            pthread_mutex_unlock(&g_lock);
            return FIRST_ATOM + i;
        }
    /* A real server already knows the standard/EWMH atoms clients ask for with
     * only_if_exists=True, so atoms are always created here. */
    (void)only_if_exists;
    Atom a = None;
    if (g_atom_count < MAX_ATOMS) {
        g_atom_names[g_atom_count] = strdup(name);
        a = FIRST_ATOM + g_atom_count++;
    }
    pthread_mutex_unlock(&g_lock);
    return a;
}

static const char* atom_name(Atom a)
{
    if (a >= FIRST_ATOM && a < FIRST_ATOM + (Atom)g_atom_count)
        return g_atom_names[a - FIRST_ATOM];
    return "?";
}

/* --------------------------------------------------------------- display */

static void init_once(void)
{
    pthread_mutexattr_t attr;
    pthread_mutexattr_init(&attr);
    pthread_mutexattr_settype(&attr, PTHREAD_MUTEX_RECURSIVE);
    pthread_mutex_init(&g_dpy_lock, &attr);
    init_keymap();
    g_event_fd = eventfd(0, EFD_NONBLOCK | EFD_CLOEXEC);
    const char* t = getenv("FTL_TRACE");
    if (t && *t && *t != '0')
        ftl_trace = 1;
}

static Display* make_display(void)
{
    Display* d = (Display*)calloc(1, sizeof(Display));
    g_visual.visualid = VISUAL_ID;
    g_visual.class_ = TrueColor;
    g_visual.red_mask = 0xff0000;
    g_visual.green_mask = 0x00ff00;
    g_visual.blue_mask = 0x0000ff;
    g_visual.bits_per_rgb = 8;
    g_visual.map_entries = 256;

    g_depth.depth = 24;
    g_depth.nvisuals = 1;
    g_depth.visuals = &g_visual;

    g_screen.display = d;
    g_screen.root = ROOT_WINDOW;
    g_screen.width = g_screen_w;
    g_screen.height = g_screen_h;
    g_screen.mwidth = g_screen_w * 254 / 960;    /* ~96 dpi in mm */
    g_screen.mheight = g_screen_h * 254 / 960;
    g_screen.ndepths = 1;
    g_screen.depths = &g_depth;
    g_screen.root_depth = 24;
    g_screen.root_visual = &g_visual;
    g_screen.cmap = 0x20;
    g_screen.white_pixel = 0xffffff;
    g_screen.black_pixel = 0;
    g_screen.max_maps = g_screen.min_maps = 1;

    d->fd = g_event_fd;
    d->proto_major_version = 11;
    d->proto_minor_version = 0;
    d->vendor = (char*)"FTLDroid";
    d->byte_order = LSBFirst;
    d->bitmap_unit = 32;
    d->bitmap_pad = 32;
    d->bitmap_bit_order = LSBFirst;
    d->release = 12000000;
    d->max_request_size = 65535;
    d->display_name = (char*)":0";
    d->default_screen = 0;
    d->nscreens = 1;
    d->screens = &g_screen;
    d->min_keycode = 8;
    d->max_keycode = 255;
    d->keysyms_per_keycode = 2;
    return d;
}

/* ------------------------------------------------------ launcher interface */

void ftl_x11_set_native_window(ANativeWindow* win, int screen_w, int screen_h)
{
    pthread_mutex_lock(&g_lock);
    g_native_window = win;
    if (screen_w > 0 && screen_h > 0) {
        g_screen_w = screen_w;
        g_screen_h = screen_h;
        g_screen.width = screen_w;
        g_screen.height = screen_h;
    }
    pthread_mutex_unlock(&g_lock);
}

ANativeWindow* ftl_x11_native_window(void)
{
    return g_native_window;
}

void ftl_x11_set_resize_callback(ftl_resize_cb cb)
{
    g_resize_cb = cb;
}

void ftl_x11_window_size(int* w, int* h)
{
    ftl_window* fw = find_window(g_main_win);
    *w = fw ? fw->w : g_screen_w;
    *h = fw ? fw->h : g_screen_h;
}

static void fill_pointer_event(XEvent* ev, int type, Window w)
{
    memset(ev, 0, sizeof(*ev));
    ev->type = type;
    ev->xbutton.window = w;
    ev->xbutton.root = ROOT_WINDOW;
    ev->xbutton.time = now_ms();
    ev->xbutton.x = ev->xbutton.x_root = g_ptr_x;
    ev->xbutton.y = ev->xbutton.y_root = g_ptr_y;
    ev->xbutton.state = g_state;
    ev->xbutton.same_screen = True;
}

void ftl_x11_inject_motion(int x, int y)
{
    if (!g_main_win) return;
    g_ptr_x = x; g_ptr_y = y;
    XEvent ev;
    fill_pointer_event(&ev, MotionNotify, g_main_win);
    push_event(&ev);
}

void ftl_x11_inject_button(int button, int pressed, int x, int y)
{
    if (!g_main_win) return;
    g_ptr_x = x; g_ptr_y = y;
    XEvent ev;
    fill_pointer_event(&ev, pressed ? ButtonPress : ButtonRelease, g_main_win);
    ev.xbutton.button = button;
    push_event(&ev);
    unsigned int bit = button >= 1 && button <= 3 ? (Button1Mask << (button - 1)) : 0;
    if (pressed) g_state |= bit; else g_state &= ~bit;
}

void ftl_x11_inject_key(int keycode, int pressed)
{
    if (!g_main_win || keycode <= 0 || keycode > 255) return;
    XEvent ev;
    fill_pointer_event(&ev, pressed ? KeyPress : KeyRelease, g_main_win);
    ev.xkey.keycode = keycode;
    push_event(&ev);
    unsigned int bit = modifier_bit(g_keymap[keycode].lower);
    if (pressed) g_state |= bit; else g_state &= ~bit;
}

void ftl_x11_inject_close(void)
{
    if (!g_main_win) return;
    XEvent ev;
    memset(&ev, 0, sizeof(ev));
    ev.type = ClientMessage;
    ev.xclient.window = g_main_win;
    ev.xclient.message_type = intern_atom("WM_PROTOCOLS", 0);
    ev.xclient.format = 32;
    ev.xclient.data.l[0] = intern_atom("WM_DELETE_WINDOW", 0);
    ev.xclient.data.l[1] = CurrentTime;
    push_event(&ev);
}

void ftl_x11_inject_focus(int focused)
{
    if (!g_main_win) return;
    XEvent ev;
    memset(&ev, 0, sizeof(ev));
    ev.type = focused ? FocusIn : FocusOut;
    ev.xfocus.window = g_main_win;
    ev.xfocus.mode = 0;    /* NotifyNormal */
    ev.xfocus.detail = 3;  /* NotifyNonlinear */
    push_event(&ev);
}

static void send_configure(ftl_window* fw)
{
    XEvent ev;
    memset(&ev, 0, sizeof(ev));
    ev.type = ConfigureNotify;
    ev.xconfigure.event = fw->id;
    ev.xconfigure.window = fw->id;
    ev.xconfigure.x = fw->x;
    ev.xconfigure.y = fw->y;
    ev.xconfigure.width = fw->w;
    ev.xconfigure.height = fw->h;
    push_event(&ev);
}

static void window_geometry_changed(ftl_window* fw)
{
    if (fw->id == g_main_win) {
        if (g_native_window)
            ANativeWindow_setBuffersGeometry(g_native_window, fw->w, fw->h, 0);
        if (g_resize_cb)
            g_resize_cb(fw->w, fw->h);
    }
    send_configure(fw);
}

/* ------------------------------------------------------- cursor visibility */

/*
 * FTL draws its own cursor sprite. MouseControl::OnRender skips it when the
 * hide flag of the global MouseControl::Mouse object is set (the same flag
 * MouseControl::SetHideMouse writes). For touch input the launcher hides it;
 * a real mouse shows it again. Addresses are for FTL 1.6.13 Linux amd64
 * (non-PIE), verified against SetHideMouse's machine code before any write.
 */
#include <sys/uio.h>

#define FTL_SETHIDEMOUSE_ADDR 0x53c020UL
#define FTL_HIDEMOUSE_FLAG    (0xa3eac0UL + 0x10d)   /* &MouseControl::Mouse.bHideMouse */
static const unsigned char k_sethidemouse_code[8] =
    { 0x40, 0x88, 0xb7, 0x0d, 0x01, 0x00, 0x00, 0xc3 };   /* movb %sil,0x10d(%rdi); ret */

static volatile int g_cursor_hidden = 1;   /* touch device: hidden by default */
static int g_cursor_patch_ok = -1;         /* -1 unchecked, 0 no, 1 yes */

static int cursor_patch_ok(void)
{
    if (g_cursor_patch_ok == 1)
        return 1;
    unsigned char buf[8];
    struct iovec l = { buf, sizeof(buf) };
    struct iovec r = { (void*)FTL_SETHIDEMOUSE_ADDR, sizeof(buf) };
    if (process_vm_readv(getpid(), &l, 1, &r, 1, 0) != (ssize_t)sizeof(buf))
        return 0;   /* not mapped yet; check again later */
    int ok = memcmp(buf, k_sethidemouse_code, sizeof(buf)) == 0;
    if (g_cursor_patch_ok < 0 || ok)
        ftl_log("cursor hiding %s", ok ? "available" : "unavailable (unexpected FTL build)");
    g_cursor_patch_ok = ok;
    return ok;
}

static void apply_cursor_visibility(void)
{
    if (g_cursor_patch_ok == 0 || !cursor_patch_ok())
        return;
    volatile unsigned char* flag = (volatile unsigned char*)FTL_HIDEMOUSE_FLAG;
    unsigned char want = g_cursor_hidden ? 1 : 0;
    static int writes, resets;
    if (*flag != want) {
        writes++;
        (void)resets;
        *flag = want;
    }
    if (writes == 1) {
        writes++;
        ftl_log("cursor flag written (%d) at %p", want, (void*)flag);
    }
}

/* called at the start of each frame's drawing (see glClear in ftl_glx.c) */
void ftl_x11_frame_hook(void)
{
    apply_cursor_visibility();
}

EXPORT void ftl_x11_set_cursor_hidden(int hidden)
{
    ftl_log("cursor %s", hidden ? "hidden (touch)" : "shown (mouse)");
    g_cursor_hidden = hidden;
    apply_cursor_visibility();
}

/* ===================================================================== Xlib */

EXPORT Status XInitThreads(void)
{
    pthread_once(&g_once, init_once);
    TRACE("XInitThreads");
    return 1;
}

EXPORT Display* XOpenDisplay(const char* name)
{
    pthread_once(&g_once, init_once);
    Display* d = make_display();
    if (!g_display)
        g_display = d;
    ftl_log("XOpenDisplay(%s) -> %p, screen %dx%d", name ? name : "NULL", (void*)d,
            g_screen_w, g_screen_h);
    return d;
}

EXPORT int XCloseDisplay(Display* d)
{
    TRACE("XCloseDisplay(%p)", (void*)d);
    return 0;   /* the display lives as long as the process */
}

EXPORT int XSynchronize(Display* d, Bool on) { (void)d; (void)on; return 0; }

EXPORT void XLockDisplay(Display* d) { (void)d; pthread_mutex_lock(&g_dpy_lock); }
EXPORT void XUnlockDisplay(Display* d) { (void)d; pthread_mutex_unlock(&g_dpy_lock); }

EXPORT int XFlush(Display* d) { (void)d; return 1; }

EXPORT int XSync(Display* d, Bool discard)
{
    (void)d;
    if (discard) {
        pthread_mutex_lock(&g_qlock);
        while (g_qcount)
            remove_at_locked(0, NULL);
        pthread_mutex_unlock(&g_qlock);
    }
    return 1;
}

EXPORT int XFree(void* p) { free(p); return 1; }

typedef int (*XErrorHandler)(Display*, void*);
static XErrorHandler g_error_handler;
EXPORT XErrorHandler XSetErrorHandler(XErrorHandler h)
{
    XErrorHandler old = g_error_handler;
    g_error_handler = h;
    return old;
}

EXPORT int XGetErrorText(Display* d, int code, char* buf, int len)
{
    (void)d;
    if (len > 0) snprintf(buf, len, "X error %d", code);
    return 0;
}

EXPORT int XGetErrorDatabaseText(Display* d, const char* name, const char* msg,
                                 const char* def, char* buf, int len)
{
    (void)d; (void)name; (void)msg;
    if (len > 0) snprintf(buf, len, "%s", def ? def : "");
    return 0;
}

EXPORT Atom XInternAtom(Display* d, const char* name, Bool only_if_exists)
{
    (void)d;
    Atom a = intern_atom(name, only_if_exists);
    TRACE("XInternAtom(%s) -> %lu", name, a);
    return a;
}

EXPORT Bool XQueryExtension(Display* d, const char* name, int* op, int* ev, int* err)
{
    (void)d;
    TRACE("XQueryExtension(%s) -> False", name);
    if (op) *op = 0;
    if (ev) *ev = 0;
    if (err) *err = 0;
    return False;
}

EXPORT char** XListExtensions(Display* d, int* n)
{
    (void)d;
    if (n) *n = 0;
    return (char**)calloc(1, sizeof(char*));
}

EXPORT int XFreeExtensionList(char** list) { free(list); return 1; }

EXPORT char* XSetLocaleModifiers(const char* m) { (void)m; return (char*)""; }

/* ---- windows */

EXPORT Window XCreateWindow(Display* d, Window parent, int x, int y,
                            unsigned int w, unsigned int h, unsigned int border,
                            int depth, unsigned int cls, Visual* visual,
                            unsigned long valuemask, XSetWindowAttributes* attrs)
{
    (void)d; (void)border; (void)depth; (void)cls; (void)visual;
    Window id = new_xid();
    pthread_mutex_lock(&g_lock);
    ftl_window* fw = NULL;
    for (int i = 0; i < MAX_WINDOWS; ++i)
        if (!g_windows[i].in_use) { fw = &g_windows[i]; break; }
    if (fw) {
        memset(fw, 0, sizeof(*fw));
        fw->in_use = 1;
        fw->id = id;
        fw->parent = parent;
        fw->x = x; fw->y = y;
        fw->w = (int)w; fw->h = (int)h;
        if ((valuemask & CWEventMask) && attrs)
            fw->event_mask = attrs->event_mask;
        if (parent == ROOT_WINDOW && !g_main_win)
            g_main_win = id;
    }
    pthread_mutex_unlock(&g_lock);
    ftl_log("XCreateWindow(parent=0x%lx, %d,%d %ux%u) -> 0x%lx%s", parent, x, y, w, h, id,
            id == g_main_win ? " [main]" : "");
    if (id == g_main_win && fw)
        window_geometry_changed(fw);
    return id;
}

EXPORT int XDestroyWindow(Display* d, Window w)
{
    (void)d;
    TRACE("XDestroyWindow(0x%lx)", w);
    pthread_mutex_lock(&g_lock);
    ftl_window* fw = find_window(w);
    if (fw) fw->in_use = 0;
    if (w == g_main_win) g_main_win = 0;
    pthread_mutex_unlock(&g_lock);
    return 1;
}

EXPORT int XMapRaised(Display* d, Window w)
{
    (void)d;
    ftl_window* fw = find_window(w);
    TRACE("XMapRaised(0x%lx)", w);
    if (!fw || fw->mapped)
        return 1;
    fw->mapped = 1;

    XEvent ev;
    memset(&ev, 0, sizeof(ev));
    ev.type = MapNotify;
    ev.xmap.event = w;
    ev.xmap.window = w;
    push_event(&ev);

    memset(&ev, 0, sizeof(ev));
    ev.type = VisibilityNotify;
    ev.xvisibility.window = w;
    ev.xvisibility.state = 0;   /* VisibilityUnobscured */
    push_event(&ev);

    send_configure(fw);

    memset(&ev, 0, sizeof(ev));
    ev.type = Expose;
    ev.xexpose.window = w;
    ev.xexpose.width = fw->w;
    ev.xexpose.height = fw->h;
    push_event(&ev);

    if (w == g_main_win) {
        ftl_x11_inject_focus(1);
        XEvent en;
        fill_pointer_event(&en, EnterNotify, w);
        push_event(&en);
    }
    return 1;
}

EXPORT int XUnmapWindow(Display* d, Window w)
{
    (void)d;
    ftl_window* fw = find_window(w);
    TRACE("XUnmapWindow(0x%lx)", w);
    if (!fw || !fw->mapped)
        return 1;
    fw->mapped = 0;
    XEvent ev;
    memset(&ev, 0, sizeof(ev));
    ev.type = UnmapNotify;
    ev.xunmap.event = w;
    ev.xunmap.window = w;
    push_event(&ev);
    return 1;
}

EXPORT int XIconifyWindow(Display* d, Window w, int screen)
{
    (void)d; (void)w; (void)screen;
    return 1;
}

static int resize_window(Window w, int x, int y, int width, int height, int move, int size)
{
    ftl_window* fw = find_window(w);
    if (!fw)
        return 1;
    if (move) { fw->x = x; fw->y = y; }
    if (size && width > 0 && height > 0) { fw->w = width; fw->h = height; }
    ftl_log("window 0x%lx -> %d,%d %dx%d", w, fw->x, fw->y, fw->w, fw->h);
    window_geometry_changed(fw);
    return 1;
}

EXPORT int XMoveWindow(Display* d, Window w, int x, int y)
{
    (void)d;
    return resize_window(w, x, y, 0, 0, 1, 0);
}

EXPORT int XResizeWindow(Display* d, Window w, unsigned int width, unsigned int height)
{
    (void)d;
    return resize_window(w, 0, 0, (int)width, (int)height, 0, 1);
}

EXPORT int XMoveResizeWindow(Display* d, Window w, int x, int y,
                             unsigned int width, unsigned int height)
{
    (void)d;
    return resize_window(w, x, y, (int)width, (int)height, 1, 1);
}

EXPORT int XSelectInput(Display* d, Window w, long mask)
{
    (void)d;
    ftl_window* fw = find_window(w);
    if (fw) fw->event_mask = mask;
    return 1;
}

EXPORT Status XQueryTree(Display* d, Window w, Window* root, Window* parent,
                         Window** children, unsigned int* n)
{
    (void)d;
    ftl_window* fw = find_window(w);
    if (root) *root = ROOT_WINDOW;
    if (parent) *parent = fw ? fw->parent : None;
    if (children) *children = NULL;
    if (n) *n = 0;
    return 1;
}

EXPORT Bool XQueryPointer(Display* d, Window w, Window* root, Window* child,
                          int* rx, int* ry, int* wx, int* wy, unsigned int* mask)
{
    (void)d; (void)w;
    if (root) *root = ROOT_WINDOW;
    if (child) *child = None;
    if (rx) *rx = g_ptr_x;
    if (ry) *ry = g_ptr_y;
    if (wx) *wx = g_ptr_x;
    if (wy) *wy = g_ptr_y;
    if (mask) *mask = g_state;
    return True;
}

EXPORT Bool XTranslateCoordinates(Display* d, Window src, Window dst, int sx, int sy,
                                  int* dx, int* dy, Window* child)
{
    (void)d;
    ftl_window* s = find_window(src);
    ftl_window* t = find_window(dst);
    int ox = (s ? s->x : 0) - (t ? t->x : 0);
    int oy = (s ? s->y : 0) - (t ? t->y : 0);
    if (dx) *dx = sx + ox;
    if (dy) *dy = sy + oy;
    if (child) *child = None;
    return True;
}

EXPORT int XWarpPointer(Display* d, Window src, Window dst, int sx, int sy,
                        unsigned int sw, unsigned int sh, int dx, int dy)
{
    (void)d; (void)src; (void)sx; (void)sy; (void)sw; (void)sh;
    if (dst == None) { dx += g_ptr_x; dy += g_ptr_y; }
    ftl_x11_inject_motion(dx, dy);
    return 1;
}

EXPORT int XGrabPointer(Display* d, Window w, Bool owner, unsigned int mask, int pm,
                        int km, Window confine, Cursor c, Time t)
{
    (void)d; (void)w; (void)owner; (void)mask; (void)pm; (void)km; (void)confine; (void)c; (void)t;
    return 0;   /* GrabSuccess */
}
EXPORT int XUngrabPointer(Display* d, Time t) { (void)d; (void)t; return 1; }
EXPORT int XGrabServer(Display* d) { (void)d; return 1; }
EXPORT int XUngrabServer(Display* d) { (void)d; return 1; }
EXPORT int XResetScreenSaver(Display* d) { (void)d; return 1; }

/* ---- properties and WM hints */

EXPORT int XChangeProperty(Display* d, Window w, Atom prop, Atom type, int format,
                           int mode, const unsigned char* data, int n)
{
    (void)d; (void)type; (void)format; (void)mode; (void)data;
    TRACE("XChangeProperty(0x%lx, %s, n=%d)", w, atom_name(prop), n);
    return 1;
}

EXPORT int XGetWindowProperty(Display* d, Window w, Atom prop, long off, long len,
                              Bool del, Atom req_type, Atom* actual_type, int* actual_format,
                              unsigned long* nitems, unsigned long* bytes_after,
                              unsigned char** out)
{
    (void)d; (void)off; (void)len; (void)del; (void)req_type;
    TRACE("XGetWindowProperty(0x%lx, %s) -> none", w, atom_name(prop));
    if (actual_type) *actual_type = None;
    if (actual_format) *actual_format = 0;
    if (nitems) *nitems = 0;
    if (bytes_after) *bytes_after = 0;
    if (out) *out = NULL;
    return Success;
}

EXPORT int XSetWMNormalHints(Display* d, Window w, void* hints) { (void)d; (void)w; (void)hints; return 1; }
EXPORT Status XSetWMProtocols(Display* d, Window w, Atom* p, int n) { (void)d; (void)w; (void)p; (void)n; return 1; }
EXPORT int XSetTransientForHint(Display* d, Window w, Window f) { (void)d; (void)w; (void)f; return 1; }
EXPORT void Xutf8SetWMProperties(Display* d, Window w, const char* name, const char* icon,
                                 char** argv, int argc, void* nh, void* wmh, void* ch)
{
    (void)d; (void)w; (void)icon; (void)argv; (void)argc; (void)nh; (void)wmh; (void)ch;
    ftl_log("window title: %s", name ? name : "(null)");
}

EXPORT int XSendEvent(Display* d, Window w, Bool propagate, long mask, XEvent* ev)
{
    (void)d; (void)propagate; (void)mask;
    if (ev->type == ClientMessage) {
        const char* mt = atom_name(ev->xclient.message_type);
        TRACE("XSendEvent(0x%lx, ClientMessage %s)", w, mt);
        if (!strcmp(mt, "_NET_WM_STATE")) {
            long action = ev->xclient.data.l[0];
            const char* a1 = atom_name((Atom)ev->xclient.data.l[1]);
            const char* a2 = atom_name((Atom)ev->xclient.data.l[2]);
            if (!strcmp(a1, "_NET_WM_STATE_FULLSCREEN") || !strcmp(a2, "_NET_WM_STATE_FULLSCREEN")) {
                ftl_window* fw = find_window(ev->xclient.window);
                if (fw && action != 0)
                    resize_window(fw->id, 0, 0, g_screen_w, g_screen_h, 1, 1);
            }
        }
        return 1;
    }
    /* events sent to our own windows go into the queue */
    XEvent copy = *ev;
    copy.xany.send_event = True;
    push_event(&copy);
    return 1;
}

/* ---- events */

EXPORT int XPending(Display* d)
{
    (void)d;
    /* polled every frame: keep the cursor state applied even if FTL resets it */
    apply_cursor_visibility();
    pthread_mutex_lock(&g_qlock);
    int n = g_qcount;
    pthread_mutex_unlock(&g_qlock);
    return n;
}

EXPORT int XEventsQueued(Display* d, int mode)
{
    (void)mode;
    return XPending(d);
}

EXPORT int XNextEvent(Display* d, XEvent* ev)
{
    (void)d;
    pthread_mutex_lock(&g_qlock);
    while (!g_qcount)
        pthread_cond_wait(&g_qcond, &g_qlock);
    remove_at_locked(0, ev);
    pthread_mutex_unlock(&g_qlock);
    return 0;
}

EXPORT int XPeekEvent(Display* d, XEvent* ev)
{
    (void)d;
    pthread_mutex_lock(&g_qlock);
    while (!g_qcount)
        pthread_cond_wait(&g_qcond, &g_qlock);
    *ev = g_queue[g_qhead];
    pthread_mutex_unlock(&g_qlock);
    return 0;
}

typedef Bool (*XPredicate)(Display*, XEvent*, XPointer);

EXPORT int XIfEvent(Display* d, XEvent* ev, XPredicate pred, XPointer arg)
{
    int scanned = 0;
    pthread_mutex_lock(&g_qlock);
    for (;;) {
        while (scanned < g_qcount) {
            XEvent candidate = g_queue[(g_qhead + scanned) % QUEUE_SIZE];
            pthread_mutex_unlock(&g_qlock);
            Bool match = pred(d, &candidate, arg);
            pthread_mutex_lock(&g_qlock);
            if (match) {
                remove_at_locked(scanned, ev);
                pthread_mutex_unlock(&g_qlock);
                return 0;
            }
            scanned++;
        }
        pthread_cond_wait(&g_qcond, &g_qlock);
    }
}

EXPORT int XWindowEvent(Display* d, Window w, long mask, XEvent* ev)
{
    (void)d;
    int scanned = 0;
    pthread_mutex_lock(&g_qlock);
    for (;;) {
        while (scanned < g_qcount) {
            XEvent* c = &g_queue[(g_qhead + scanned) % QUEUE_SIZE];
            if (c->xany.window == w && (mask_for_type(c->type) & mask)) {
                remove_at_locked(scanned, ev);
                pthread_mutex_unlock(&g_qlock);
                return 0;
            }
            scanned++;
        }
        pthread_cond_wait(&g_qcond, &g_qlock);
    }
}

EXPORT Bool XFilterEvent(XEvent* ev, Window w) { (void)ev; (void)w; return False; }
EXPORT Bool XGetEventData(Display* d, XGenericEventCookie* c) { (void)d; (void)c; return False; }
EXPORT void XFreeEventData(Display* d, XGenericEventCookie* c) { (void)d; (void)c; }

/* ---- keyboard */

EXPORT KeySym XkbKeycodeToKeysym(Display* d, unsigned int kc, int group, int level)
{
    (void)d; (void)group;
    if (kc > 255) return 0;
    return level ? g_keymap[kc].upper : g_keymap[kc].lower;
}

EXPORT int XLookupString(XKeyEvent* ev, char* buf, int n, KeySym* ks, void* status)
{
    (void)status;
    KeySym k = keysym_for(ev->keycode, ev->state);
    if (ks) *ks = k;
    return keysym_to_char(k, buf, n);
}

#define XLookupNone   1
#define XLookupChars  2
#define XLookupKeySym 3
#define XLookupBoth   4

EXPORT int Xutf8LookupString(void* ic, XKeyEvent* ev, char* buf, int n, KeySym* ks, Status* status)
{
    (void)ic;
    KeySym k = keysym_for(ev->keycode, ev->state);
    if (ks) *ks = k;
    int len = ev->type == KeyPress ? keysym_to_char(k, buf, n) : 0;
    if (status)
        *status = k ? (len ? XLookupBoth : XLookupKeySym) : XLookupNone;
    return len;
}

EXPORT void* XOpenIM(Display* d, void* db, char* res_name, char* res_class)
{
    (void)d; (void)db; (void)res_name; (void)res_class;
    return calloc(1, 64);
}
EXPORT Status XCloseIM(void* im) { free(im); return 1; }
EXPORT void* XCreateIC(void* im, ...) { (void)im; return calloc(1, 64); }
EXPORT void XDestroyIC(void* ic) { free(ic); }
EXPORT char* XGetICValues(void* ic, ...) { (void)ic; return NULL; }
EXPORT void XSetICFocus(void* ic) { (void)ic; }

/* ---- resources with no visible effect here */

EXPORT Colormap XCreateColormap(Display* d, Window w, Visual* v, int alloc)
{
    (void)d; (void)w; (void)v; (void)alloc;
    return new_xid();
}
EXPORT int XFreeColormap(Display* d, Colormap c) { (void)d; (void)c; return 1; }

EXPORT void* XCreateGC(Display* d, Drawable dr, unsigned long mask, void* values)
{
    (void)d; (void)dr; (void)mask; (void)values;
    return calloc(1, 128);
}
EXPORT int XFreeGC(Display* d, void* gc) { (void)d; free(gc); return 1; }

EXPORT Pixmap XCreatePixmap(Display* d, Drawable dr, unsigned int w, unsigned int h, unsigned int depth)
{
    (void)d; (void)dr; (void)w; (void)h; (void)depth;
    return new_xid();
}
EXPORT Pixmap XCreateBitmapFromData(Display* d, Drawable dr, const char* data,
                                    unsigned int w, unsigned int h)
{
    (void)d; (void)dr; (void)data; (void)w; (void)h;
    return new_xid();
}
EXPORT int XFreePixmap(Display* d, Pixmap p) { (void)d; (void)p; return 1; }

EXPORT Cursor XCreatePixmapCursor(Display* d, Pixmap src, Pixmap mask, void* fg, void* bg,
                                  unsigned int x, unsigned int y)
{
    (void)d; (void)src; (void)mask; (void)fg; (void)bg; (void)x; (void)y;
    return new_xid();
}
EXPORT int XDefineCursor(Display* d, Window w, Cursor c) { (void)d; (void)w; (void)c; return 1; }
EXPORT int XFreeCursor(Display* d, Cursor c) { (void)d; (void)c; return 1; }

EXPORT void* XGetImage(Display* d, Drawable dr, int x, int y, unsigned int w, unsigned int h,
                       unsigned long planes, int format)
{
    (void)d; (void)dr; (void)x; (void)y; (void)w; (void)h; (void)planes; (void)format;
    return NULL;
}

/* fonts and 2D drawing (only used by error dialogs) */
EXPORT void* XLoadQueryFont(Display* d, const char* name)
{
    (void)d;
    ftl_log("XLoadQueryFont(%s) -> NULL", name ? name : "");
    return NULL;
}
EXPORT int XFreeFont(Display* d, void* f) { (void)d; (void)f; return 1; }
EXPORT int XTextExtents16(void* f, const void* s, int n, int* dir, int* asc, int* desc, void* overall)
{
    (void)f; (void)s; (void)n;
    if (dir) *dir = 0;
    if (asc) *asc = 0;
    if (desc) *desc = 0;
    if (overall) memset(overall, 0, 12);
    return 1;
}
EXPORT int XDrawString16(Display* d, Drawable dr, void* gc, int x, int y, const void* s, int n)
{
    (void)d; (void)dr; (void)gc; (void)x; (void)y; (void)s; (void)n;
    return 1;
}
EXPORT int XFillRectangle(Display* d, Drawable dr, void* gc, int x, int y,
                          unsigned int w, unsigned int h)
{
    (void)d; (void)dr; (void)gc; (void)x; (void)y; (void)w; (void)h;
    return 1;
}

/* Data symbols Box64's libX11 wrapper reads at load time. */
static void noop_mutex(void* m) { (void)m; }
EXPORT void (*_XLockMutex_fn)(void*) = noop_mutex;
EXPORT void (*_XUnlockMutex_fn)(void*) = noop_mutex;
