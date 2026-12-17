/*
 * ftl_alsa.c - the libasound PCM playback subset used by FTL, on AAudio.
 *
 * hw/sw params objects are allocated by the guest (alloca of
 * snd_pcm_hw_params_sizeof()), so they are plain structs here.
 */
#include <errno.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <unistd.h>
#include <aaudio/AAudio.h>

#include "ftl_x11.h"   /* ftl_log */

#define EXPORT __attribute__((visibility("default")))

typedef unsigned long snd_pcm_uframes_t;
typedef long snd_pcm_sframes_t;

#define SND_PCM_STREAM_PLAYBACK       0
#define SND_PCM_NONBLOCK              0x1
#define SND_PCM_ACCESS_RW_INTERLEAVED 3
#define SND_PCM_FORMAT_S16_LE         2
#define SND_PCM_FORMAT_FLOAT_LE       14

typedef struct {
    int access;
    int format;
    unsigned int channels;
    unsigned int rate;
    snd_pcm_uframes_t period;
    snd_pcm_uframes_t buffer;
} hw_params;

typedef struct {
    snd_pcm_uframes_t avail_min;
} sw_params;

typedef struct {
    AAudioStream* stream;
    hw_params hw;
    int nonblock;
    int frame_bytes;
} ftl_pcm;

/* --------------------------------------------------------------- AAudio */

static void close_stream(ftl_pcm* p)
{
    if (p->stream) {
        AAudioStream_requestStop(p->stream);
        AAudioStream_close(p->stream);
        p->stream = NULL;
    }
}

static int open_stream(ftl_pcm* p)
{
    AAudioStreamBuilder* b = NULL;
    aaudio_result_t r = AAudio_createStreamBuilder(&b);
    if (r != AAUDIO_OK) {
        ftl_log("AAudio_createStreamBuilder failed: %s", AAudio_convertResultToText(r));
        return -ENODEV;
    }
    AAudioStreamBuilder_setDirection(b, AAUDIO_DIRECTION_OUTPUT);
    AAudioStreamBuilder_setSharingMode(b, AAUDIO_SHARING_MODE_SHARED);
    AAudioStreamBuilder_setPerformanceMode(b, AAUDIO_PERFORMANCE_MODE_NONE);
    AAudioStreamBuilder_setUsage(b, AAUDIO_USAGE_GAME);
    AAudioStreamBuilder_setContentType(b, AAUDIO_CONTENT_TYPE_SONIFICATION);
    AAudioStreamBuilder_setSampleRate(b, (int32_t)p->hw.rate);
    AAudioStreamBuilder_setChannelCount(b, (int32_t)p->hw.channels);
    AAudioStreamBuilder_setFormat(b, p->hw.format == SND_PCM_FORMAT_FLOAT_LE
                                         ? AAUDIO_FORMAT_PCM_FLOAT : AAUDIO_FORMAT_PCM_I16);
    AAudioStreamBuilder_setBufferCapacityInFrames(b, (int32_t)(p->hw.buffer * 4 > 8192 ? p->hw.buffer * 4 : 8192));
    r = AAudioStreamBuilder_openStream(b, &p->stream);
    AAudioStreamBuilder_delete(b);
    if (r != AAUDIO_OK) {
        ftl_log("AAudio openStream failed: %s", AAudio_convertResultToText(r));
        p->stream = NULL;
        return -ENODEV;
    }
    /* Android's buffer: at least the game's, and at least two device bursts */
    int32_t burst = AAudioStream_getFramesPerBurst(p->stream);
    int32_t want = (int32_t)p->hw.buffer;
    if (want < burst * 2) want = burst * 2;
    AAudioStream_setBufferSizeInFrames(p->stream, want);
    r = AAudioStream_requestStart(p->stream);
    if (r != AAUDIO_OK) {
        ftl_log("AAudio requestStart failed: %s", AAudio_convertResultToText(r));
        close_stream(p);
        return -ENODEV;
    }
    ftl_log("audio: %u Hz, %u ch, %s, period %lu, buffer %lu (device %d Hz)",
            p->hw.rate, p->hw.channels,
            p->hw.format == SND_PCM_FORMAT_FLOAT_LE ? "float" : "s16",
            p->hw.period, p->hw.buffer, AAudioStream_getSampleRate(p->stream));
    return 0;
}

/* ------------------------------------------------------------------ PCM */

EXPORT int snd_pcm_open(ftl_pcm** pcm, const char* name, int stream, int mode)
{
    ftl_log("snd_pcm_open(%s, stream=%d, mode=0x%x)", name ? name : "", stream, mode);
    if (stream != SND_PCM_STREAM_PLAYBACK)
        return -ENOENT;
    ftl_pcm* p = (ftl_pcm*)calloc(1, sizeof(ftl_pcm));
    p->nonblock = (mode & SND_PCM_NONBLOCK) != 0;
    *pcm = p;
    return 0;
}

EXPORT int snd_pcm_close(ftl_pcm* p)
{
    if (!p) return 0;
    close_stream(p);
    free(p);
    return 0;
}

EXPORT int snd_pcm_nonblock(ftl_pcm* p, int nonblock)
{
    p->nonblock = nonblock != 0;
    return 0;
}

EXPORT size_t snd_pcm_hw_params_sizeof(void) { return 128; }
EXPORT size_t snd_pcm_sw_params_sizeof(void) { return 64; }

EXPORT int snd_pcm_hw_params_any(ftl_pcm* p, hw_params* hw)
{
    (void)p;
    memset(hw, 0, sizeof(*hw));
    hw->access = SND_PCM_ACCESS_RW_INTERLEAVED;
    hw->format = SND_PCM_FORMAT_S16_LE;
    hw->channels = 2;
    hw->rate = 48000;
    hw->period = 1024;
    hw->buffer = 4096;
    return 0;
}

EXPORT int snd_pcm_hw_params_set_access(ftl_pcm* p, hw_params* hw, int access)
{
    (void)p;
    if (access != SND_PCM_ACCESS_RW_INTERLEAVED)
        return -EINVAL;
    hw->access = access;
    return 0;
}

EXPORT int snd_pcm_hw_params_set_format(ftl_pcm* p, hw_params* hw, int format)
{
    (void)p;
    if (format != SND_PCM_FORMAT_S16_LE && format != SND_PCM_FORMAT_FLOAT_LE)
        return -EINVAL;
    hw->format = format;
    return 0;
}

EXPORT int snd_pcm_hw_params_set_channels(ftl_pcm* p, hw_params* hw, unsigned int ch)
{
    (void)p;
    if (ch < 1 || ch > 2)
        return -EINVAL;
    hw->channels = ch;
    return 0;
}

EXPORT int snd_pcm_hw_params_set_rate(ftl_pcm* p, hw_params* hw, unsigned int rate, int dir)
{
    (void)p; (void)dir;
    if (rate < 8000 || rate > 192000)
        return -EINVAL;
    hw->rate = rate;
    return 0;
}

EXPORT int snd_pcm_hw_params_set_rate_near(ftl_pcm* p, hw_params* hw, unsigned int* rate, int* dir)
{
    (void)p;
    if (*rate < 8000) *rate = 8000;
    if (*rate > 192000) *rate = 192000;
    hw->rate = *rate;
    if (dir) *dir = 0;
    return 0;
}

EXPORT int snd_pcm_hw_params_set_rate_resample(ftl_pcm* p, hw_params* hw, unsigned int v)
{
    (void)p; (void)hw; (void)v;
    return 0;
}

EXPORT int snd_pcm_hw_params_set_period_size_near(ftl_pcm* p, hw_params* hw,
                                                  snd_pcm_uframes_t* v, int* dir)
{
    (void)p;
    if (*v < 64) *v = 64;
    if (*v > 16384) *v = 16384;
    if (*v > hw->buffer / 2) *v = hw->buffer / 2;   /* like ALSA: at least 2 periods per buffer */
    hw->period = *v;
    if (dir) *dir = 0;
    return 0;
}

EXPORT int snd_pcm_hw_params_set_buffer_size_near(ftl_pcm* p, hw_params* hw, snd_pcm_uframes_t* v)
{
    (void)p;
    /* Grant the requested size as ALSA would; the period is fitted to it
     * afterwards. (Changing the buffer here made FTL's mixer wrap wrongly.) */
    if (*v < 128) *v = 128;
    if (*v > 65536) *v = 65536;
    hw->buffer = *v;
    if (hw->period > hw->buffer / 2) hw->period = hw->buffer / 2;
    return 0;
}

EXPORT int snd_pcm_hw_params_get_period_size(const hw_params* hw, snd_pcm_uframes_t* v, int* dir)
{
    *v = hw->period;
    if (dir) *dir = 0;
    return 0;
}
EXPORT int snd_pcm_hw_params_get_period_size_min(const hw_params* hw, snd_pcm_uframes_t* v, int* dir)
{
    (void)hw;
    *v = 64;
    if (dir) *dir = 0;
    return 0;
}
EXPORT int snd_pcm_hw_params_get_period_size_max(const hw_params* hw, snd_pcm_uframes_t* v, int* dir)
{
    (void)hw;
    *v = 16384;
    if (dir) *dir = 0;
    return 0;
}
EXPORT int snd_pcm_hw_params_get_buffer_size(const hw_params* hw, snd_pcm_uframes_t* v)
{
    *v = hw->buffer;
    return 0;
}
EXPORT int snd_pcm_hw_params_get_buffer_size_min(const hw_params* hw, snd_pcm_uframes_t* v)
{
    *v = hw->period * 2;
    return 0;
}
EXPORT int snd_pcm_hw_params_get_buffer_size_max(const hw_params* hw, snd_pcm_uframes_t* v)
{
    (void)hw;
    *v = 65536;
    return 0;
}
EXPORT int snd_pcm_hw_params_get_rate(const hw_params* hw, unsigned int* v, int* dir)
{
    *v = hw->rate;
    if (dir) *dir = 0;
    return 0;
}

EXPORT int snd_pcm_hw_params(ftl_pcm* p, hw_params* hw)
{
    close_stream(p);
    p->hw = *hw;
    int sample = hw->format == SND_PCM_FORMAT_FLOAT_LE ? 4 : 2;
    p->frame_bytes = sample * (int)hw->channels;
    return open_stream(p);
}

EXPORT int snd_pcm_sw_params_current(ftl_pcm* p, sw_params* sw)
{
    (void)p;
    memset(sw, 0, sizeof(*sw));
    return 0;
}
EXPORT int snd_pcm_sw_params_set_avail_min(ftl_pcm* p, sw_params* sw, snd_pcm_uframes_t v)
{
    (void)p;
    sw->avail_min = v;
    return 0;
}
EXPORT int snd_pcm_sw_params(ftl_pcm* p, sw_params* sw) { (void)p; (void)sw; return 0; }

EXPORT snd_pcm_sframes_t snd_pcm_writei(ftl_pcm* p, const void* buf, snd_pcm_uframes_t frames)
{
    if (!p->stream) {
        if (open_stream(p) < 0)
            return -EIO;
    }
    int64_t timeout = p->nonblock ? 0 : 1000000000LL;   /* 1 s */
    aaudio_result_t r = AAudioStream_write(p->stream, buf, (int32_t)frames, timeout);
    if (r == AAUDIO_ERROR_DISCONNECTED) {
        ftl_log("audio device changed; reopening stream");
        close_stream(p);
        return -EPIPE;   /* caller recovers via snd_pcm_recover and rewrites */
    }
    if (r < 0) {
        ftl_log("AAudioStream_write failed: %s", AAudio_convertResultToText(r));
        return -EIO;
    }
    if (r == 0 && p->nonblock)
        return -EAGAIN;
    return r;
}

/* Free space in the output buffer, in frames. */
static long pcm_avail(ftl_pcm* p)
{
    if (!p->stream) return (long)p->hw.buffer;
    int64_t queued = AAudioStream_getFramesWritten(p->stream) - AAudioStream_getFramesRead(p->stream);
    long size = (long)p->hw.buffer;
    long avail = size - (long)queued;
    return avail < 0 ? 0 : avail;
}

/*
 * Like ALSA: block until at least one period can be written (or the timeout
 * expires). FTL waits here, then does a non-blocking write and retries on
 * EAGAIN - so returning "ready" while the buffer is full makes it drop audio.
 */
EXPORT int snd_pcm_wait(ftl_pcm* p, int timeout_ms)
{
    long need = (long)(p->hw.period ? p->hw.period : 256);
    struct timespec t0;
    clock_gettime(CLOCK_MONOTONIC, &t0);
    for (;;) {
        if (pcm_avail(p) >= need)
            return 1;
        if (timeout_ms >= 0) {
            struct timespec t;
            clock_gettime(CLOCK_MONOTONIC, &t);
            long ms = (t.tv_sec - t0.tv_sec) * 1000 + (t.tv_nsec - t0.tv_nsec) / 1000000;
            if (ms >= timeout_ms)
                return 0;
        }
        usleep(1000);
    }
}

EXPORT int snd_pcm_recover(ftl_pcm* p, int err, int silent)
{
    (void)silent;
    if (err == -EPIPE || err == -ESTRPIPE || err == -EINTR) {
        if (!p->stream)
            open_stream(p);
        return 0;
    }
    return err;
}

EXPORT int snd_pcm_drain(ftl_pcm* p)
{
    if (p->stream)
        AAudioStream_requestStop(p->stream);
    return 0;
}

EXPORT int snd_pcm_drop(ftl_pcm* p)
{
    if (p->stream) {
        AAudioStream_requestPause(p->stream);
        AAudioStream_requestFlush(p->stream);
        AAudioStream_requestStart(p->stream);
    }
    return 0;
}
