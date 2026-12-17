/*
 * ftl_glx.c - GLX 1.4 entry points implemented on EGL + OpenGL ES 2.
 *
 * The guest's desktop OpenGL calls are translated by gl4es; this file only
 * manages contexts and the window surface.  There is a single drawable: the
 * Android window handed over by the launcher.
 */
#include <pthread.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <EGL/egl.h>
#include <EGL/eglext.h>
#include <android/native_window.h>

#include "ftl_x11.h"

#define EXPORT __attribute__((visibility("default")))
#define TRACE(...) do { if (ftl_trace) ftl_log(__VA_ARGS__); } while (0)

/* provided by gl4es */
extern void* gl4es_GetProcAddress(const char* name);

typedef XID GLXDrawable;
typedef XID GLXWindow;

typedef struct {
    int id;
} ftl_fbconfig;

typedef struct {
    EGLContext egl;
    GLXDrawable draw;
} ftl_context;

static ftl_fbconfig g_fbconfig = { 1 };

static EGLDisplay g_egl_dpy = EGL_NO_DISPLAY;
static EGLConfig  g_egl_cfg;
static EGLint     g_egl_format;
static EGLSurface g_egl_surface = EGL_NO_SURFACE;
static ANativeWindow* g_surface_window;    /* window g_egl_surface was made for */
static __thread ftl_context* t_current;

/* surface hand-over between the UI thread and the render thread */
static pthread_mutex_t g_surf_lock = PTHREAD_MUTEX_INITIALIZER;
static pthread_cond_t  g_surf_cond = PTHREAD_COND_INITIALIZER;
static int g_surface_lost;       /* UI thread asks the render thread to drop the surface */
static int g_surface_released;   /* render thread confirms */
static int g_render_thread_active;

/* ------------------------------------------------------------------- EGL */

static int egl_init(void)
{
    if (g_egl_dpy != EGL_NO_DISPLAY)
        return 1;
    g_egl_dpy = eglGetDisplay(EGL_DEFAULT_DISPLAY);
    if (g_egl_dpy == EGL_NO_DISPLAY || !eglInitialize(g_egl_dpy, NULL, NULL)) {
        ftl_log("eglInitialize failed: 0x%x", eglGetError());
        g_egl_dpy = EGL_NO_DISPLAY;
        return 0;
    }
    const EGLint attribs[] = {
        EGL_RENDERABLE_TYPE, EGL_OPENGL_ES2_BIT,
        EGL_SURFACE_TYPE, EGL_WINDOW_BIT,
        EGL_RED_SIZE, 8, EGL_GREEN_SIZE, 8, EGL_BLUE_SIZE, 8,
        EGL_ALPHA_SIZE, 0,
        EGL_DEPTH_SIZE, 24,
        EGL_STENCIL_SIZE, 8,
        EGL_NONE
    };
    EGLint n = 0;
    if (!eglChooseConfig(g_egl_dpy, attribs, &g_egl_cfg, 1, &n) || n < 1) {
        ftl_log("eglChooseConfig failed: 0x%x", eglGetError());
        return 0;
    }
    eglGetConfigAttrib(g_egl_dpy, g_egl_cfg, EGL_NATIVE_VISUAL_ID, &g_egl_format);
    ftl_log("EGL ready: %s / %s", eglQueryString(g_egl_dpy, EGL_VENDOR),
            eglQueryString(g_egl_dpy, EGL_VERSION));
    return 1;
}

/* Wait until the launcher has given us a window, then build a surface for it.
 * Called on the render thread. */
static int ensure_surface(void)
{
    pthread_mutex_lock(&g_surf_lock);
    while (!ftl_x11_native_window() || g_surface_lost)
        pthread_cond_wait(&g_surf_cond, &g_surf_lock);
    ANativeWindow* win = ftl_x11_native_window();
    pthread_mutex_unlock(&g_surf_lock);

    if (g_egl_surface != EGL_NO_SURFACE && g_surface_window == win)
        return 1;
    if (g_egl_surface != EGL_NO_SURFACE) {
        eglDestroySurface(g_egl_dpy, g_egl_surface);
        g_egl_surface = EGL_NO_SURFACE;
    }
    int w, h;
    ftl_x11_window_size(&w, &h);
    ANativeWindow_setBuffersGeometry(win, w, h, g_egl_format);
    g_egl_surface = eglCreateWindowSurface(g_egl_dpy, g_egl_cfg, win, NULL);
    if (g_egl_surface == EGL_NO_SURFACE) {
        ftl_log("eglCreateWindowSurface failed: 0x%x", eglGetError());
        return 0;
    }
    g_surface_window = win;
    ftl_log("EGL surface created (%dx%d)", w, h);
    return 1;
}

static void handle_surface_loss(void)
{
    pthread_mutex_lock(&g_surf_lock);
    int lost = g_surface_lost;
    pthread_mutex_unlock(&g_surf_lock);
    if (!lost)
        return;

    EGLContext ctx = t_current ? t_current->egl : EGL_NO_CONTEXT;
    eglMakeCurrent(g_egl_dpy, EGL_NO_SURFACE, EGL_NO_SURFACE, ctx);
    if (g_egl_surface != EGL_NO_SURFACE)
        eglDestroySurface(g_egl_dpy, g_egl_surface);
    g_egl_surface = EGL_NO_SURFACE;
    g_surface_window = NULL;
    ftl_log("surface released; waiting for a new one");

    pthread_mutex_lock(&g_surf_lock);
    g_surface_released = 1;
    pthread_cond_broadcast(&g_surf_cond);
    pthread_mutex_unlock(&g_surf_lock);

    /* blocks (game paused) until the launcher provides a new window */
    if (ensure_surface() && ctx != EGL_NO_CONTEXT)
        eglMakeCurrent(g_egl_dpy, g_egl_surface, g_egl_surface, ctx);
}

/* Launcher (UI thread): the Android surface is about to be destroyed. */
EXPORT void ftl_glx_surface_lost(void)
{
    pthread_mutex_lock(&g_surf_lock);
    g_surface_lost = 1;
    g_surface_released = 0;
    if (g_render_thread_active && g_egl_surface != EGL_NO_SURFACE) {
        struct timespec ts;
        clock_gettime(CLOCK_REALTIME, &ts);
        ts.tv_sec += 2;   /* don't hang the UI thread if the game is stuck */
        while (!g_surface_released)
            if (pthread_cond_timedwait(&g_surf_cond, &g_surf_lock, &ts))
                break;
    }
    pthread_mutex_unlock(&g_surf_lock);
}

/* Launcher (UI thread): a new surface is available (after ftl_x11_set_native_window). */
EXPORT void ftl_glx_surface_ready(void)
{
    pthread_mutex_lock(&g_surf_lock);
    g_surface_lost = 0;
    pthread_cond_broadcast(&g_surf_cond);
    pthread_mutex_unlock(&g_surf_lock);
}

/* ------------------------------------------------------------------- GLX */

EXPORT Bool glXQueryExtension(Display* d, int* err, int* ev)
{
    (void)d;
    if (err) *err = 0;
    if (ev) *ev = 0;
    return True;
}

EXPORT Bool glXQueryVersion(Display* d, int* major, int* minor)
{
    (void)d;
    if (major) *major = 1;
    if (minor) *minor = 4;
    return True;
}

static const char* k_glx_extensions =
    "GLX_ARB_get_proc_address GLX_ARB_create_context GLX_EXT_swap_control "
    "GLX_SGI_swap_control GLX_MESA_swap_control";

EXPORT const char* glXQueryExtensionsString(Display* d, int screen)
{
    (void)d; (void)screen;
    return k_glx_extensions;
}

EXPORT const char* glXGetClientString(Display* d, int name)
{
    (void)d;
    return name == 1 ? "FTLDroid" : name == 2 ? "1.4" : k_glx_extensions;
}

EXPORT const char* glXQueryServerString(Display* d, int screen, int name)
{
    (void)screen;
    return glXGetClientString(d, name);
}

static void log_attribs(const char* fn, const int* a)
{
    if (!ftl_trace || !a) return;
    char buf[512]; int o = 0;
    for (int i = 0; a[i] && i < 64 && o < (int)sizeof(buf) - 24; i += 2)
        o += snprintf(buf + o, sizeof(buf) - o, "0x%x=%d ", a[i], a[i + 1]);
    ftl_log("%s(%s)", fn, buf);
}

EXPORT void** glXChooseFBConfig(Display* d, int screen, const int* attribs, int* n)
{
    (void)d; (void)screen;
    log_attribs("glXChooseFBConfig", attribs);
    egl_init();
    void** list = (void**)malloc(sizeof(void*) * 2);
    list[0] = &g_fbconfig;
    list[1] = NULL;
    if (n) *n = 1;
    return list;
}

EXPORT void** glXGetFBConfigs(Display* d, int screen, int* n)
{
    return glXChooseFBConfig(d, screen, NULL, n);
}

EXPORT int glXGetFBConfigAttrib(Display* d, void* cfg, int attr, int* value)
{
    (void)d; (void)cfg;
    int v = 0;
    switch (attr) {
    case 0x8013: v = 1; break;          /* GLX_FBCONFIG_ID */
    case 0x0002: v = 24; break;         /* GLX_BUFFER_SIZE */
    case 0x0005: v = 1; break;          /* GLX_DOUBLEBUFFER */
    case 0x0008: case 0x0009: case 0x000a: v = 8; break;  /* RED/GREEN/BLUE */
    case 0x000b: v = 0; break;          /* GLX_ALPHA_SIZE */
    case 0x000c: v = 24; break;         /* GLX_DEPTH_SIZE */
    case 0x000d: v = 8; break;          /* GLX_STENCIL_SIZE */
    case 0x8010: v = 1; break;          /* GLX_DRAWABLE_TYPE: GLX_WINDOW_BIT */
    case 0x8011: v = 1; break;          /* GLX_RENDER_TYPE: GLX_RGBA_BIT */
    case 0x8012: v = 1; break;          /* GLX_X_RENDERABLE */
    case 0x0022: v = 0x8002; break;     /* GLX_X_VISUAL_TYPE: GLX_TRUE_COLOR */
    case 0x800b: v = 0x21; break;       /* GLX_VISUAL_ID */
    case 0x0020: v = 0x8000; break;     /* GLX_CONFIG_CAVEAT: GLX_NONE */
    case 100000: v = 0; break;          /* GLX_SAMPLE_BUFFERS */
    case 100001: v = 0; break;          /* GLX_SAMPLES */
    }
    if (value) *value = v;
    return Success;
}

static XVisualInfo* make_visual_info(Display* d)
{
    XVisualInfo* vi = (XVisualInfo*)calloc(1, sizeof(XVisualInfo));
    Screen* s = &d->screens[0];
    vi->visual = s->root_visual;
    vi->visualid = s->root_visual->visualid;
    vi->screen = 0;
    vi->depth = 24;
    vi->class_ = TrueColor;
    vi->red_mask = 0xff0000;
    vi->green_mask = 0x00ff00;
    vi->blue_mask = 0x0000ff;
    vi->colormap_size = 256;
    vi->bits_per_rgb = 8;
    return vi;
}

EXPORT XVisualInfo* glXGetVisualFromFBConfig(Display* d, void* cfg)
{
    (void)cfg;
    return make_visual_info(d);
}

EXPORT XVisualInfo* glXChooseVisual(Display* d, int screen, int* attribs)
{
    (void)screen;
    log_attribs("glXChooseVisual", attribs);
    egl_init();
    return make_visual_info(d);
}

static ftl_context* create_context(ftl_context* share)
{
    if (!egl_init())
        return NULL;
    const EGLint attribs[] = { EGL_CONTEXT_CLIENT_VERSION, 2, EGL_NONE };
    EGLContext egl = eglCreateContext(g_egl_dpy, g_egl_cfg,
                                      share ? share->egl : EGL_NO_CONTEXT, attribs);
    if (egl == EGL_NO_CONTEXT) {
        ftl_log("eglCreateContext failed: 0x%x", eglGetError());
        return NULL;
    }
    ftl_context* c = (ftl_context*)calloc(1, sizeof(ftl_context));
    c->egl = egl;
    ftl_log("GL context created %p", (void*)c);
    return c;
}

EXPORT void* glXCreateNewContext(Display* d, void* cfg, int type, void* share, Bool direct)
{
    (void)d; (void)cfg; (void)type; (void)direct;
    return create_context((ftl_context*)share);
}

EXPORT void* glXCreateContext(Display* d, XVisualInfo* vi, void* share, Bool direct)
{
    (void)d; (void)vi; (void)direct;
    return create_context((ftl_context*)share);
}

EXPORT void* glXCreateContextAttribsARB(Display* d, void* cfg, void* share, Bool direct,
                                        const int* attribs)
{
    (void)d; (void)cfg; (void)direct;
    log_attribs("glXCreateContextAttribsARB", attribs);
    return create_context((ftl_context*)share);
}

EXPORT void glXDestroyContext(Display* d, void* ctx)
{
    (void)d;
    ftl_context* c = (ftl_context*)ctx;
    if (!c) return;
    if (t_current == c) {
        eglMakeCurrent(g_egl_dpy, EGL_NO_SURFACE, EGL_NO_SURFACE, EGL_NO_CONTEXT);
        t_current = NULL;
    }
    eglDestroyContext(g_egl_dpy, c->egl);
    free(c);
}

EXPORT GLXWindow glXCreateWindow(Display* d, void* cfg, Window win, const int* attribs)
{
    (void)d; (void)cfg; (void)attribs;
    TRACE("glXCreateWindow(0x%lx)", win);
    return win;
}

EXPORT void glXDestroyWindow(Display* d, GLXWindow w) { (void)d; (void)w; }

EXPORT Bool glXMakeContextCurrent(Display* d, GLXDrawable draw, GLXDrawable read, void* ctx)
{
    (void)d; (void)read;
    ftl_context* c = (ftl_context*)ctx;
    if (!c || !draw) {
        eglMakeCurrent(g_egl_dpy, EGL_NO_SURFACE, EGL_NO_SURFACE, EGL_NO_CONTEXT);
        t_current = NULL;
        return True;
    }
    pthread_mutex_lock(&g_surf_lock);
    g_render_thread_active = 1;
    pthread_mutex_unlock(&g_surf_lock);
    if (!ensure_surface())
        return False;
    if (!eglMakeCurrent(g_egl_dpy, g_egl_surface, g_egl_surface, c->egl)) {
        ftl_log("eglMakeCurrent failed: 0x%x", eglGetError());
        return False;
    }
    c->draw = draw;
    t_current = c;
    ftl_log("glXMakeContextCurrent(0x%lx, %p) ok", draw, ctx);
    return True;
}

EXPORT Bool glXMakeCurrent(Display* d, GLXDrawable draw, void* ctx)
{
    return glXMakeContextCurrent(d, draw, draw, ctx);
}

EXPORT void* glXGetCurrentContext(void) { return t_current; }
EXPORT GLXDrawable glXGetCurrentDrawable(void) { return t_current ? t_current->draw : None; }
EXPORT GLXDrawable glXGetCurrentReadDrawable(void) { return glXGetCurrentDrawable(); }
EXPORT Bool glXIsDirect(Display* d, void* ctx) { (void)d; (void)ctx; return True; }

EXPORT void glXSwapBuffers(Display* d, GLXDrawable draw)
{
    (void)d; (void)draw;
    handle_surface_loss();
    if (g_egl_surface == EGL_NO_SURFACE)
        return;
    if (!eglSwapBuffers(g_egl_dpy, g_egl_surface)) {
        EGLint err = eglGetError();
        ftl_log("eglSwapBuffers failed: 0x%x", err);
        if (err == EGL_BAD_SURFACE || err == EGL_BAD_NATIVE_WINDOW) {
            eglDestroySurface(g_egl_dpy, g_egl_surface);
            g_egl_surface = EGL_NO_SURFACE;
            g_surface_window = NULL;
            if (ensure_surface() && t_current)
                eglMakeCurrent(g_egl_dpy, g_egl_surface, g_egl_surface, t_current->egl);
        }
    }
}

EXPORT void glXWaitGL(void) {}
EXPORT void glXWaitX(void) {}

static int swap_interval(int interval)
{
    if (g_egl_dpy != EGL_NO_DISPLAY)
        eglSwapInterval(g_egl_dpy, interval);
    return 0;
}
EXPORT void glXSwapIntervalEXT(Display* d, GLXDrawable draw, int interval)
{
    (void)d; (void)draw;
    swap_interval(interval);
}
EXPORT int glXSwapIntervalSGI(int interval) { return swap_interval(interval); }
EXPORT int glXSwapIntervalMESA(unsigned int interval) { return swap_interval((int)interval); }

/* ------------------------------------------------------- frame hook */

/* FTL starts each frame's drawing with glClear, after the game update and
 * before anything (the cursor included) is drawn: the launcher's cursor
 * visibility is reapplied there, since per-frame game logic resets it. */
void ftl_x11_frame_hook(void);
typedef void (*glClear_fn)(unsigned int);
static glClear_fn g_real_glClear;

EXPORT void glClear(unsigned int mask)
{
    ftl_x11_frame_hook();
    if (!g_real_glClear)
        g_real_glClear = (glClear_fn)gl4es_GetProcAddress("glClear");
    g_real_glClear(mask);
}

/* ------------------------------------------------------- proc address */

typedef struct { const char* name; void* fn; } proc_entry;

EXPORT void* glXGetProcAddress(const char* name);

static const proc_entry k_glx_procs[] = {
#define P(n) { #n, (void*)n }
    P(glXQueryExtension), P(glXQueryVersion), P(glXQueryExtensionsString),
    P(glXGetClientString), P(glXQueryServerString), P(glXChooseFBConfig),
    P(glXGetFBConfigs), P(glXGetFBConfigAttrib), P(glXGetVisualFromFBConfig),
    P(glXChooseVisual), P(glXCreateNewContext), P(glXCreateContext),
    P(glXCreateContextAttribsARB), P(glXDestroyContext), P(glXCreateWindow),
    P(glXDestroyWindow), P(glXMakeContextCurrent), P(glXMakeCurrent),
    P(glXGetCurrentContext), P(glXGetCurrentDrawable), P(glXGetCurrentReadDrawable),
    P(glXIsDirect), P(glXSwapBuffers), P(glXWaitGL), P(glXWaitX),
    P(glXSwapIntervalEXT), P(glXSwapIntervalSGI), P(glXSwapIntervalMESA),
    P(glXGetProcAddress),
#undef P
    { "glXGetProcAddressARB", (void*)glXGetProcAddress },
};

EXPORT void* glXGetProcAddress(const char* name)
{
    if (!name) return NULL;
    if (name[0] == 'g' && name[1] == 'l' && name[2] == 'X') {
        for (size_t i = 0; i < sizeof(k_glx_procs) / sizeof(k_glx_procs[0]); ++i)
            if (!strcmp(k_glx_procs[i].name, name))
                return k_glx_procs[i].fn;
        TRACE("glXGetProcAddress(%s) -> NULL", name);
        return NULL;
    }
    if (!strcmp(name, "glClear"))
        return (void*)glClear;
    void* p = gl4es_GetProcAddress(name);
    if (!p) TRACE("glXGetProcAddress(%s) -> NULL", name);
    return p;
}

EXPORT void* glXGetProcAddressARB(const char* name) { return glXGetProcAddress(name); }
