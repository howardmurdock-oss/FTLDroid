/*
 * ftl_alsa.c - the libasound PCM playback subset used by FTL, on AAudio.
 *
 * hw/sw params objects are allocated by the guest (alloca of
 * snd_pcm_hw_params_sizeof()), so they are plain structs here.
 *
 * Android only gives its low-latency (fast mixer) path to streams that use a
 * data callback, so the game's writes go into a ring buffer the size of the
 * ALSA buffer FTL asked for, and AAudio's callback thread drains it. FTL's
 * waits, non-blocking writes and free-space checks all work on that ring.
 */
#include <errno.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <stdint.h>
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
    /* ring buffer between the game (writer) and AAudio's callback (reader) */
    unsigned char* ring;
    uint32_t ring_frames;
    uint64_t wpos, rpos;    /* frames written / read so far (atomic) */
    int flush;              /* set by the game: the callback discards what's queued */
    int disconnected;       /* set by the error callback: output device changed */
    int primed;             /* the game has written something (underruns count from here) */
    int32_t underruns;      /* callbacks the ring couldn't fill */
    int32_t burst;          /* Android's burst size, in frames */
    int32_t seen_underruns; /* underruns already answered by grow_on_underrun() */
    int64_t started_ns;     /* stream start, for the latency reports */
    int64_t next_report_ns;
    int64_t last_report_ns;
    int reports;
    int32_t last_underruns;
} ftl_pcm;

static int64_t now_ns(void)
{
    struct timespec t;
    clock_gettime(CLOCK_MONOTONIC, &t);
    return (int64_t)t.tv_sec * 1000000000LL + t.tv_nsec;
}

/* ring size the shim aims for, in frames (FTL asks for 1024) */
#define RING_TARGET 512
/* the most bursts Android's buffer grows to after underruns */
#define MAX_BURSTS 4

#define LOAD(x)     __atomic_load_n(&(x), __ATOMIC_ACQUIRE)
#define STORE(x, v) __atomic_store_n(&(x), (v), __ATOMIC_RELEASE)

/* frames queued in the ring */
static uint32_t ring_fill(ftl_pcm* p) { return (uint32_t)(LOAD(p->wpos) - LOAD(p->rpos)); }

/* --------------------------------------------------------------- AAudio */

/* AAudio's audio thread: copy queued frames out of the ring, silence for the rest. */
static aaudio_data_callback_result_t on_audio(AAudioStream* s, void* user, void* out, int32_t frames)
{
    (void)s;
    ftl_pcm* p = (ftl_pcm*)user;
    uint64_t r = p->rpos, w = LOAD(p->wpos);
    if (LOAD(p->flush)) {
        r = w;
        STORE(p->flush, 0);
    }
    uint32_t n = (uint32_t)(w - r);
    if (n > (uint32_t)frames) n = (uint32_t)frames;
    int fb = p->frame_bytes;
    uint32_t at = (uint32_t)(r % p->ring_frames);
    uint32_t first = n < p->ring_frames - at ? n : p->ring_frames - at;
    memcpy(out, p->ring + (size_t)at * fb, (size_t)first * fb);
    memcpy((unsigned char*)out + (size_t)first * fb, p->ring, (size_t)(n - first) * fb);
    if (n < (uint32_t)frames) {
        memset((unsigned char*)out + (size_t)n * fb, 0, (size_t)(frames - n) * fb);
        if (LOAD(p->primed)) __atomic_add_fetch(&p->underruns, 1, __ATOMIC_RELAXED);
    }
    STORE(p->rpos, r + n);
    return AAUDIO_CALLBACK_RESULT_CONTINUE;
}

/* The output device went away (headphones unplugged, Bluetooth...): reopen on the next write. */
static void on_audio_error(AAudioStream* s, void* user, aaudio_result_t err)
{
    (void)s;
    if (err == AAUDIO_ERROR_DISCONNECTED) STORE(((ftl_pcm*)user)->disconnected, 1);
}

static void close_stream(ftl_pcm* p)
{
    if (p->stream) {
        AAudioStream_requestStop(p->stream);
        AAudioStream_close(p->stream);   /* waits for the callback to finish */
        p->stream = NULL;
    }
}

static int open_stream(ftl_pcm* p)
{
    /* Two periods (FTL: 2 x 256 frames, ~11 ms) are enough; FTL keeps whatever
     * ring it gets nearly full, so a bigger one only adds delay. */
    uint32_t want_frames = (uint32_t)p->hw.buffer;
    if (want_frames > RING_TARGET) want_frames = RING_TARGET;
    if (want_frames < 2 * (uint32_t)p->hw.period) want_frames = 2 * (uint32_t)p->hw.period;
    if (!p->ring || p->ring_frames != want_frames) {
        free(p->ring);
        p->ring = (unsigned char*)calloc(want_frames, (size_t)p->frame_bytes);
        p->ring_frames = want_frames;
    }
    p->wpos = p->rpos = 0;
    p->flush = p->disconnected = p->primed = 0;
    p->underruns = 0;

    AAudioStreamBuilder* b = NULL;
    aaudio_result_t r = AAudio_createStreamBuilder(&b);
    if (r != AAUDIO_OK) {
        ftl_log("AAudio_createStreamBuilder failed: %s", AAudio_convertResultToText(r));
        return -ENODEV;
    }
    AAudioStreamBuilder_setDirection(b, AAUDIO_DIRECTION_OUTPUT);
    AAudioStreamBuilder_setSharingMode(b, AAUDIO_SHARING_MODE_SHARED);
    AAudioStreamBuilder_setPerformanceMode(b, AAUDIO_PERFORMANCE_MODE_LOW_LATENCY);
    AAudioStreamBuilder_setUsage(b, AAUDIO_USAGE_GAME);
    AAudioStreamBuilder_setContentType(b, AAUDIO_CONTENT_TYPE_SONIFICATION);
    AAudioStreamBuilder_setSampleRate(b, (int32_t)p->hw.rate);
    AAudioStreamBuilder_setChannelCount(b, (int32_t)p->hw.channels);
    AAudioStreamBuilder_setFormat(b, p->hw.format == SND_PCM_FORMAT_FLOAT_LE
                                         ? AAUDIO_FORMAT_PCM_FLOAT : AAUDIO_FORMAT_PCM_I16);
    AAudioStreamBuilder_setDataCallback(b, on_audio, p);
    AAudioStreamBuilder_setErrorCallback(b, on_audio_error, p);
    r = AAudioStreamBuilder_openStream(b, &p->stream);
    AAudioStreamBuilder_delete(b);
    if (r != AAUDIO_OK) {
        ftl_log("AAudio openStream failed: %s", AAudio_convertResultToText(r));
        p->stream = NULL;
        return -ENODEV;
    }
    /* the ring already absorbs the game's timing; Android keeps two bursts */
    int32_t burst = AAudioStream_getFramesPerBurst(p->stream);
    /* Android keeps one burst to start with; grow_on_underrun() adds more if needed */
    p->burst = burst;
    AAudioStream_setBufferSizeInFrames(p->stream, burst);
    r = AAudioStream_requestStart(p->stream);
    if (r != AAUDIO_OK) {
        ftl_log("AAudio requestStart failed: %s", AAudio_convertResultToText(r));
        close_stream(p);
        return -ENODEV;
    }
    aaudio_performance_mode_t got = AAudioStream_getPerformanceMode(p->stream);
    ftl_log("audio: %u Hz, %u ch, %s, period %lu, buffer %lu, ring %u; device %d Hz, %s path, "
            "burst %d, Android buffer %d frames",
            p->hw.rate, p->hw.channels,
            p->hw.format == SND_PCM_FORMAT_FLOAT_LE ? "float" : "s16",
            p->hw.period, p->hw.buffer, p->ring_frames, AAudioStream_getSampleRate(p->stream),
            got == AAUDIO_PERFORMANCE_MODE_LOW_LATENCY ? "low-latency" : "normal",
            burst, AAudioStream_getBufferSizeInFrames(p->stream));
    p->started_ns = now_ns();
    p->next_report_ns = p->started_ns + 5000000000LL;
    p->last_report_ns = p->started_ns;
    p->reports = 0;
    p->last_underruns = 0;
    p->seen_underruns = 0;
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
    free(p->ring);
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

/*
 * Logs the measured output delay (from a frame the game writes to the speaker)
 * and the underrun count: about 5 s and 15 s after the stream starts, then every
 * minute, and at once (at most every 10 s) when underruns rise.
 */
static void report_latency(ftl_pcm* p)
{
    int64_t now = now_ns();
    int32_t under = LOAD(p->underruns) + AAudioStream_getXRunCount(p->stream);
    int urgent = under > p->last_underruns && now - p->last_report_ns >= 10000000000LL;
    if (now < p->next_report_ns && !urgent) return;
    int64_t pos = 0, when = 0;
    if (AAudioStream_getTimestamp(p->stream, CLOCK_MONOTONIC, &pos, &when) == AAUDIO_OK && p->hw.rate) {
        /* queued in our ring, plus handed to Android but not yet played */
        int64_t pending = (int64_t)ring_fill(p) + AAudioStream_getFramesWritten(p->stream) - pos;
        double ms = (double)pending * 1000.0 / p->hw.rate - (now - when) / 1e6;
        ftl_log("audio: output delay %.0f ms, underruns %d", ms, under);
    } else {
        ftl_log("audio: underruns %d (no timestamp yet)", under);
    }
    p->last_underruns = under;
    p->last_report_ns = now;
    p->reports++;
    p->next_report_ns = now + (p->reports == 1 ? 10000000000LL : 60000000000LL);
}

/*
 * After an underrun (the game or Android ran late), give Android's buffer one
 * more burst of slack, up to MAX_BURSTS: a little more delay, no more gaps.
 */
static void grow_on_underrun(ftl_pcm* p)
{
    int32_t under = LOAD(p->underruns) + AAudioStream_getXRunCount(p->stream);
    if (under <= p->seen_underruns) return;
    p->seen_underruns = under;
    int32_t size = AAudioStream_getBufferSizeInFrames(p->stream);
    if (size < p->burst * MAX_BURSTS) {
        int32_t got = AAudioStream_setBufferSizeInFrames(p->stream, size + p->burst);
        if (got > 0) ftl_log("audio: underrun; Android buffer now %d frames", got);
    }
}

/* Free space in the ring, in frames. */
static long pcm_avail(ftl_pcm* p)
{
    if (!p->stream) return (long)p->hw.buffer;
    return (long)p->ring_frames - (long)ring_fill(p);
}

EXPORT snd_pcm_sframes_t snd_pcm_writei(ftl_pcm* p, const void* buf, snd_pcm_uframes_t frames)
{
    if (p->stream && LOAD(p->disconnected)) {
        ftl_log("audio device changed; reopening stream");
        close_stream(p);
        return -EPIPE;   /* caller recovers via snd_pcm_recover and rewrites */
    }
    if (!p->stream) {
        if (open_stream(p) < 0)
            return -EIO;
    }
    const unsigned char* src = (const unsigned char*)buf;
    int fb = p->frame_bytes;
    snd_pcm_uframes_t done = 0;
    int64_t deadline = now_ns() + 1000000000LL;   /* blocking writes give up after 1 s */
    while (done < frames) {
        uint64_t w = p->wpos;
        uint32_t space = p->ring_frames - (uint32_t)(w - LOAD(p->rpos));
        uint32_t n = frames - done < space ? (uint32_t)(frames - done) : space;
        if (n > 0) {
            uint32_t at = (uint32_t)(w % p->ring_frames);
            uint32_t first = n < p->ring_frames - at ? n : p->ring_frames - at;
            memcpy(p->ring + (size_t)at * fb, src + (size_t)done * fb, (size_t)first * fb);
            memcpy(p->ring, src + (size_t)(done + first) * fb, (size_t)(n - first) * fb);
            STORE(p->wpos, w + n);
            STORE(p->primed, 1);
            done += n;
            continue;
        }
        if (p->nonblock || now_ns() > deadline) break;
        usleep(1000);
    }
    grow_on_underrun(p);
    report_latency(p);
    if (done == 0 && p->nonblock)
        return -EAGAIN;
    return (snd_pcm_sframes_t)done;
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
    if (p->stream) {
        int64_t deadline = now_ns() + 1000000000LL;
        while (ring_fill(p) > 0 && now_ns() < deadline) usleep(1000);
        AAudioStream_requestStop(p->stream);
    }
    return 0;
}

EXPORT int snd_pcm_drop(ftl_pcm* p)
{
    if (p->stream) STORE(p->flush, 1);   /* the callback discards what's queued */
    return 0;
}
