/*
 * ftl_host.c - JNI glue between GameActivity and the in-process Box64.
 *
 * Box64 runs FTL on a dedicated thread.  The activity feeds it a window
 * (Surface), input events and lifecycle changes; the X11/GLX/ALSA shims in
 * this same library turn those into what the Linux game expects.
 */
#include <dlfcn.h>
#include <fcntl.h>
#include <jni.h>
#include <pthread.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include <android/native_window_jni.h>

#include "ftl_x11.h"

#define EXPORT __attribute__((visibility("default")))
#define JFN(name) Java_com_ftldroid_launcher_GameActivity_##name

void ftl_glx_surface_lost(void);
void ftl_glx_surface_ready(void);
int ftl_x11_keycode_from_android(int android_keycode);
typedef void (*ftl_message_cb)(const char*, const char*);
void ftl_set_message_callback(ftl_message_cb cb);

static JavaVM* g_vm;
static jclass g_activity_class;
static jmethodID g_on_resize, g_on_message, g_on_exit;
static ANativeWindow* g_window;

/* ------------------------------------------------------ Java callbacks */

static JNIEnv* attach_env(void)
{
    JNIEnv* env = NULL;
    if ((*g_vm)->GetEnv(g_vm, (void**)&env, JNI_VERSION_1_6) == JNI_OK)
        return env;
    (*g_vm)->AttachCurrentThread(g_vm, &env, NULL);
    return env;
}

static void on_resize(int w, int h)
{
    JNIEnv* env = attach_env();
    if (env && g_on_resize)
        (*env)->CallStaticVoidMethod(env, g_activity_class, g_on_resize, w, h);
}

static void on_message(const char* title, const char* msg)
{
    JNIEnv* env = attach_env();
    if (!env || !g_on_message) return;
    jstring t = (*env)->NewStringUTF(env, title);
    jstring m = (*env)->NewStringUTF(env, msg);
    (*env)->CallStaticVoidMethod(env, g_activity_class, g_on_message, t, m);
    (*env)->DeleteLocalRef(env, t);
    (*env)->DeleteLocalRef(env, m);
}

EXPORT jint JNI_OnLoad(JavaVM* vm, void* reserved)
{
    (void)reserved;
    g_vm = vm;
    JNIEnv* env;
    if ((*vm)->GetEnv(vm, (void**)&env, JNI_VERSION_1_6) != JNI_OK)
        return JNI_ERR;
    jclass cls = (*env)->FindClass(env, "com/ftldroid/launcher/GameActivity");
    if (!cls) return JNI_ERR;
    g_activity_class = (jclass)(*env)->NewGlobalRef(env, cls);
    g_on_resize  = (*env)->GetStaticMethodID(env, cls, "onGameResize", "(II)V");
    g_on_message = (*env)->GetStaticMethodID(env, cls, "onGameMessage", "(Ljava/lang/String;Ljava/lang/String;)V");
    g_on_exit    = (*env)->GetStaticMethodID(env, cls, "onGameExit", "(I)V");
    ftl_x11_set_resize_callback(on_resize);
    ftl_set_message_callback(on_message);
    return JNI_VERSION_1_6;
}

/* --------------------------------------------------------- surface */

EXPORT void JFN(nativeSetSurface)(JNIEnv* env, jclass cls, jobject surface, jint sw, jint sh)
{
    (void)cls;
    ANativeWindow* old = g_window;
    g_window = surface ? ANativeWindow_fromSurface(env, surface) : NULL;
    ftl_x11_set_native_window(g_window, sw, sh);
    if (g_window)
        ftl_glx_surface_ready();
    if (old)
        ANativeWindow_release(old);
    ftl_log("surface set: %p (screen %dx%d)", (void*)g_window, sw, sh);
}

EXPORT void JFN(nativeSurfaceDestroyed)(JNIEnv* env, jclass cls)
{
    (void)env; (void)cls;
    ftl_glx_surface_lost();          /* waits for the render thread to let go */
    ftl_x11_set_native_window(NULL, 0, 0);
    if (g_window) {
        ANativeWindow_release(g_window);
        g_window = NULL;
    }
    ftl_log("surface destroyed");
}

/* ------------------------------------------------------------ input */

EXPORT void JFN(nativeMotion)(JNIEnv* env, jclass cls, jint x, jint y)
{
    (void)env; (void)cls;
    ftl_x11_inject_motion(x, y);
}

EXPORT void JFN(nativeButton)(JNIEnv* env, jclass cls, jint button, jboolean down, jint x, jint y)
{
    (void)env; (void)cls;
    ftl_x11_inject_button(button, down, x, y);
}

EXPORT jboolean JFN(nativeKey)(JNIEnv* env, jclass cls, jint android_keycode, jboolean down)
{
    (void)env; (void)cls;
    int kc = ftl_x11_keycode_from_android(android_keycode);
    if (!kc) return JNI_FALSE;
    ftl_x11_inject_key(kc, down);
    return JNI_TRUE;
}

void ftl_x11_set_cursor_hidden(int hidden);

EXPORT void JFN(nativeSetCursorHidden)(JNIEnv* env, jclass cls, jboolean hidden)
{
    (void)env; (void)cls;
    ftl_x11_set_cursor_hidden(hidden);
}

EXPORT void JFN(nativeFocus)(JNIEnv* env, jclass cls, jboolean focused)
{
    (void)env; (void)cls;
    ftl_x11_inject_focus(focused);
}

EXPORT void JFN(nativeClose)(JNIEnv* env, jclass cls)
{
    (void)env; (void)cls;
    ftl_x11_inject_close();
}

/* ------------------------------------------------------- game thread */

typedef int (*box64_main_fn)(int, const char**, char**);

typedef struct {
    char* box64_path;
    char* log_path;
    int argc;
    char** argv;
} launch_args;

static void* game_thread(void* p)
{
    launch_args* a = (launch_args*)p;

    int fd = open(a->log_path, O_WRONLY | O_CREAT | O_TRUNC | O_CLOEXEC, 0644);
    if (fd >= 0) {
        dup2(fd, 1);
        dup2(fd, 2);
        close(fd);
        setvbuf(stdout, NULL, _IOLBF, 0);
        setvbuf(stderr, NULL, _IONBF, 0);
    }

    const char* cwd = getenv("FTL_CWD");
    if (cwd && chdir(cwd) != 0)
        ftl_log("chdir(%s) failed", cwd);

    void* h = dlopen(a->box64_path, RTLD_NOW | RTLD_GLOBAL);
    if (!h) {
        ftl_log("cannot load %s: %s", a->box64_path, dlerror());
        return NULL;
    }
    box64_main_fn box64_main = (box64_main_fn)dlsym(h, "box64_main");
    if (!box64_main) {
        ftl_log("box64_main not found: %s", dlerror());
        return NULL;
    }

    extern char** environ;
    ftl_log("starting box64 (%d args)", a->argc);
    int code = box64_main(a->argc, (const char**)a->argv, environ);
    ftl_log("box64 returned %d", code);

    JNIEnv* env = attach_env();
    if (env && g_on_exit)
        (*env)->CallStaticVoidMethod(env, g_activity_class, g_on_exit, code);
    (*g_vm)->DetachCurrentThread(g_vm);
    return NULL;
}

static char* dup_jstring(JNIEnv* env, jstring s)
{
    const char* c = (*env)->GetStringUTFChars(env, s, NULL);
    char* r = strdup(c);
    (*env)->ReleaseStringUTFChars(env, s, c);
    return r;
}

EXPORT jint JFN(nativeStart)(JNIEnv* env, jclass cls, jstring box64_path, jobjectArray argv,
                             jobjectArray envp, jstring log_path)
{
    (void)cls;
    static int started;
    if (started) return 1;
    started = 1;

    /* environment for box64 and the guest */
    jsize ne = (*env)->GetArrayLength(env, envp);
    for (jsize i = 0; i < ne; ++i) {
        jstring s = (jstring)(*env)->GetObjectArrayElement(env, envp, i);
        char* kv = dup_jstring(env, s);
        char* eq = strchr(kv, '=');
        if (eq) {
            *eq = 0;
            setenv(kv, eq + 1, 1);
        }
        free(kv);
        (*env)->DeleteLocalRef(env, s);
    }

    launch_args* a = (launch_args*)calloc(1, sizeof(launch_args));
    a->box64_path = dup_jstring(env, box64_path);
    a->log_path = dup_jstring(env, log_path);
    /* argv strings must be contiguous, like on a real process stack: Box64
     * shifts them in place to drop its own argv[0] ("setproctitle" style). */
    a->argc = (*env)->GetArrayLength(env, argv);
    a->argv = (char**)calloc((size_t)a->argc + 1, sizeof(char*));
    char** tmp = (char**)calloc((size_t)a->argc, sizeof(char*));
    size_t total = 0;
    for (int i = 0; i < a->argc; ++i) {
        jstring s = (jstring)(*env)->GetObjectArrayElement(env, argv, i);
        tmp[i] = dup_jstring(env, s);
        total += strlen(tmp[i]) + 1;
        (*env)->DeleteLocalRef(env, s);
    }
    char* block = (char*)calloc(1, total + 1);
    char* w = block;
    for (int i = 0; i < a->argc; ++i) {
        size_t l = strlen(tmp[i]) + 1;
        memcpy(w, tmp[i], l);
        a->argv[i] = w;
        w += l;
        free(tmp[i]);
    }
    free(tmp);

    pthread_attr_t attr;
    pthread_attr_init(&attr);
    pthread_attr_setstacksize(&attr, 16 * 1024 * 1024);
    pthread_t t;
    int r = pthread_create(&t, &attr, game_thread, a);
    pthread_attr_destroy(&attr);
    if (r) {
        ftl_log("pthread_create failed: %d", r);
        return -1;
    }
    pthread_detach(t);
    return 0;
}
