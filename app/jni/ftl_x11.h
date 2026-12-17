/*
 * ftl_x11.h - minimal Xlib-compatible types for the FTLDroid shim.
 *
 * The guest (x86_64 Linux code running under Box64) reads several of these
 * structures directly through Xlib macros (DefaultScreen, RootWindow,
 * DisplayWidth, ...), and Box64's libX11 wrapper inspects Display internals.
 * Layouts therefore follow Xlib's LP64 ABI, which is identical on x86_64 and
 * aarch64.
 */
#ifndef FTL_X11_H
#define FTL_X11_H

#include <stdint.h>
#include <android/native_window.h>

typedef unsigned long XID;
typedef XID Window;
typedef XID Drawable;
typedef XID Pixmap;
typedef XID Cursor;
typedef XID Colormap;
typedef XID Font;
typedef unsigned long Atom;
typedef unsigned long Time;
typedef unsigned long VisualID;
typedef unsigned char KeyCode;
typedef XID KeySym;
typedef int Bool;
typedef int Status;
typedef char* XPointer;

#define None            0L
#define True            1
#define False           0
#define Success         0
#define CurrentTime     0L

/* event types */
#define KeyPress          2
#define KeyRelease        3
#define ButtonPress       4
#define ButtonRelease     5
#define MotionNotify      6
#define EnterNotify       7
#define LeaveNotify       8
#define FocusIn           9
#define FocusOut         10
#define Expose           12
#define VisibilityNotify 15
#define UnmapNotify      18
#define MapNotify        19
#define ConfigureNotify  22
#define PropertyNotify   28
#define ClientMessage    33
#define GenericEvent     35

/* event masks */
#define KeyPressMask            (1L<<0)
#define KeyReleaseMask          (1L<<1)
#define ButtonPressMask         (1L<<2)
#define ButtonReleaseMask       (1L<<3)
#define EnterWindowMask         (1L<<4)
#define LeaveWindowMask         (1L<<5)
#define PointerMotionMask       (1L<<6)
#define ExposureMask            (1L<<15)
#define VisibilityChangeMask    (1L<<16)
#define StructureNotifyMask     (1L<<17)
#define FocusChangeMask         (1L<<21)
#define PropertyChangeMask      (1L<<22)

/* key/button state masks */
#define ShiftMask    (1<<0)
#define LockMask     (1<<1)
#define ControlMask  (1<<2)
#define Mod1Mask     (1<<3)
#define Button1Mask  (1<<8)
#define Button2Mask  (1<<9)
#define Button3Mask  (1<<10)

#define TrueColor 4
#define LSBFirst  0

/* ---------------------------------------------------------------- structs */

typedef struct {
    void*         ext_data;
    VisualID      visualid;
    int           class_;
    unsigned long red_mask, green_mask, blue_mask;
    int           bits_per_rgb;
    int           map_entries;
} Visual;

typedef struct {
    int     depth;
    int     nvisuals;
    Visual* visuals;
} Depth;

struct _XDisplay;

typedef struct {
    void*             ext_data;
    struct _XDisplay* display;
    Window            root;
    int               width, height;
    int               mwidth, mheight;
    int               ndepths;
    Depth*            depths;
    int               root_depth;
    Visual*           root_visual;
    void*             default_gc;
    Colormap          cmap;
    unsigned long     white_pixel;
    unsigned long     black_pixel;
    int               max_maps, min_maps;
    int               backing_store;
    Bool              save_unders;
    long              root_input_mask;
} Screen;

typedef struct {
    Visual*       visual;
    VisualID      visualid;
    int           screen;
    int           depth;
    int           class_;
    unsigned long red_mask;
    unsigned long green_mask;
    unsigned long blue_mask;
    int           colormap_size;
    int           bits_per_rgb;
} XVisualInfo;

/* Full _XDisplay (Xlibint.h) layout, as Box64's wrapper expects it. */
typedef struct _XDisplay {
    void*  ext_data;
    void*  free_funcs;
    int    fd;
    int    conn_checker;
    int    proto_major_version;
    int    proto_minor_version;
    char*  vendor;
    XID    resource_base;
    XID    resource_mask;
    XID    resource_id;
    int    resource_shift;
    XID  (*resource_alloc)(void*);
    int    byte_order;
    int    bitmap_unit;
    int    bitmap_pad;
    int    bitmap_bit_order;
    int    nformats;
    void*  pixmap_format;
    int    vnumber;
    int    release;
    void  *head, *tail;
    int    qlen;
    unsigned long last_request_read;
    unsigned long request;
    char*  last_req;
    char*  buffer;
    char*  bufptr;
    char*  bufmax;
    unsigned max_request_size;
    void** db;
    int  (*synchandler)(void*);
    char*  display_name;
    int    default_screen;
    int    nscreens;
    Screen* screens;
    unsigned long motion_buffer;
    volatile unsigned long flags;
    int    min_keycode;
    int    max_keycode;
    void*  keysyms;
    void*  modifiermap;
    int    keysyms_per_keycode;
    char*  xdefaults;
    char*  scratch_buffer;
    unsigned long scratch_length;
    int    ext_number;
    void*  ext_procs;
    int  (*event_vec[128])(void*, void*, void*);
    int  (*wire_vec[128])(void*, void*, void*);
    XID    lock_meaning;
    void*  lock;
    void*  async_handlers;
    unsigned long bigreq_size;
    void*  lock_fns;
    void (*idlist_alloc)(void*, void*, int);
    void*  key_bindings;
    XID    cursor_font;
    void** atoms;
    unsigned int mode_switch;
    unsigned int num_lock;
    void*  context_db;
    int (**error_vec)(void*, void*, void*);
    struct { void *defaultCCCs, *clientCmaps, *perVisualIntensityMaps; } cms;
    void*  im_filters;
    void*  qfree;
    unsigned long next_event_serial_num;
    void*  flushes;
    void*  im_fd_info;
    int    im_fd_length;
    void*  conn_watchers;
    int    watcher_count;
    void*  filedes;
    int  (*savedsynchandler)(void*);
    XID    resource_max;
    int    xcmisc_opcode;
    void** xkb_info;
    void** trans_conn;
    void** xcb;
    unsigned int next_cookie;
    int  (*generic_event_vec[128])(void*, void*, void*);
    int  (*generic_event_copy_vec[128])(void*, void*, void*);
    void*  cookiejar;
    unsigned long last_request_read_upper32bit;
    unsigned long request_upper32bit;
    void*  error_threads;
    void*  exit_handler;
    void*  exit_handler_data;
} Display;

/* ----------------------------------------------------------------- events */

typedef struct {
    int type; unsigned long serial; Bool send_event; Display* display;
    Window window;
} XAnyEvent;

typedef struct {
    int type; unsigned long serial; Bool send_event; Display* display;
    Window window, root, subwindow;
    Time time;
    int x, y, x_root, y_root;
    unsigned int state;
    unsigned int keycode;
    Bool same_screen;
} XKeyEvent;

typedef struct {
    int type; unsigned long serial; Bool send_event; Display* display;
    Window window, root, subwindow;
    Time time;
    int x, y, x_root, y_root;
    unsigned int state;
    unsigned int button;
    Bool same_screen;
} XButtonEvent;

typedef struct {
    int type; unsigned long serial; Bool send_event; Display* display;
    Window window, root, subwindow;
    Time time;
    int x, y, x_root, y_root;
    unsigned int state;
    char is_hint;
    Bool same_screen;
} XMotionEvent;

typedef struct {
    int type; unsigned long serial; Bool send_event; Display* display;
    Window window, root, subwindow;
    Time time;
    int x, y, x_root, y_root;
    int mode, detail;
    Bool same_screen, focus;
    unsigned int state;
} XCrossingEvent;

typedef struct {
    int type; unsigned long serial; Bool send_event; Display* display;
    Window window;
    int mode, detail;
} XFocusChangeEvent;

typedef struct {
    int type; unsigned long serial; Bool send_event; Display* display;
    Window window;
    int x, y, width, height, count;
} XExposeEvent;

typedef struct {
    int type; unsigned long serial; Bool send_event; Display* display;
    Window event, window;
    Bool override_redirect;
} XMapEvent;

typedef struct {
    int type; unsigned long serial; Bool send_event; Display* display;
    Window event, window;
    Bool from_configure;
} XUnmapEvent;

typedef struct {
    int type; unsigned long serial; Bool send_event; Display* display;
    Window event, window;
    int x, y, width, height, border_width;
    Window above;
    Bool override_redirect;
} XConfigureEvent;

typedef struct {
    int type; unsigned long serial; Bool send_event; Display* display;
    Window window;
    int state;
} XVisibilityEvent;

typedef struct {
    int type; unsigned long serial; Bool send_event; Display* display;
    Window window;
    Atom message_type;
    int format;
    union { char b[20]; short s[10]; long l[5]; } data;
} XClientMessageEvent;

typedef union {
    int                 type;
    XAnyEvent           xany;
    XKeyEvent           xkey;
    XButtonEvent        xbutton;
    XMotionEvent        xmotion;
    XCrossingEvent      xcrossing;
    XFocusChangeEvent   xfocus;
    XExposeEvent        xexpose;
    XMapEvent           xmap;
    XUnmapEvent         xunmap;
    XConfigureEvent     xconfigure;
    XVisibilityEvent    xvisibility;
    XClientMessageEvent xclient;
    long                pad[24];
} XEvent;

typedef struct {
    int type; unsigned long serial; Bool send_event; Display* display;
    int extension; int evtype; unsigned int cookie; void* data;
} XGenericEventCookie;

typedef struct {
    int x, y;
    int width, height;
    int border_width;
    int depth;
    Visual* visual;
    Window root;
    int class_;
    int bit_gravity;
    int win_gravity;
    int backing_store;
    unsigned long backing_planes;
    unsigned long backing_pixel;
    Bool save_under;
    long your_event_mask;
    long all_event_masks;
    long do_not_propagate_mask;
    Bool override_redirect;
    Colormap colormap;
    Bool map_installed;
    int map_state;
    Screen* screen;
} XWindowAttributes;

typedef struct {
    Pixmap background_pixmap;
    unsigned long background_pixel;
    Pixmap border_pixmap;
    unsigned long border_pixel;
    int bit_gravity;
    int win_gravity;
    int backing_store;
    unsigned long backing_planes;
    unsigned long backing_pixel;
    Bool save_under;
    long event_mask;
    long do_not_propagate_mask;
    Bool override_redirect;
    Colormap colormap;
    Cursor cursor;
} XSetWindowAttributes;

#define CWEventMask (1L<<11)

/* ------------------------------------------------- shared shim interface */

/* Set by the launcher (JNI side). */
void ftl_x11_set_native_window(ANativeWindow* win, int screen_w, int screen_h);
ANativeWindow* ftl_x11_native_window(void);

/* Input injection from the launcher, in X window coordinates. */
void ftl_x11_inject_motion(int x, int y);
void ftl_x11_inject_button(int button, int pressed, int x, int y);
void ftl_x11_inject_key(int keycode, int pressed);
void ftl_x11_inject_close(void);
void ftl_x11_inject_focus(int focused);

/* Window geometry requested by the guest (for the launcher's letterboxing). */
void ftl_x11_window_size(int* w, int* h);
typedef void (*ftl_resize_cb)(int w, int h);
void ftl_x11_set_resize_callback(ftl_resize_cb cb);

/* Logging */
void ftl_log(const char* fmt, ...) __attribute__((format(printf, 1, 2)));
extern int ftl_trace;   /* log every X11/GLX call when non-zero */

#endif
