/* ftl_util.c - small helpers for the setup screen (no game code involved). */
#include <jni.h>
#include <unistd.h>

/* JavaSteam's depot downloader keeps its state in relative paths; the app's
 * process starts in "/", which isn't writable. */
JNIEXPORT jboolean JNICALL
Java_com_ftldroid_launcher_SetupActivity_nativeChdir(JNIEnv* env, jclass cls, jstring path)
{
    (void)cls;
    const char* p = (*env)->GetStringUTFChars(env, path, NULL);
    int r = chdir(p);
    (*env)->ReleaseStringUTFChars(env, path, p);
    return r == 0;
}
