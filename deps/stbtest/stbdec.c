/*
 * stbdec: decode an Ogg Vorbis file to raw interleaved float32 (test tool).
 * Built natively and as x86_64 (run under Box64) to compare decoders.
 * Usage: stbdec in.ogg out.f32 [seconds]
 */
#include <stdio.h>
#include <stdlib.h>
#define STB_VORBIS_NO_PUSHDATA_API
#include "stb_vorbis.c"

int main(int argc, char** argv)
{
    if (argc < 3) { fprintf(stderr, "usage: %s in.ogg out.f32 [seconds]\n", argv[0]); return 2; }
    int err = 0;
    stb_vorbis* v = stb_vorbis_open_filename(argv[1], &err, NULL);
    if (!v) { fprintf(stderr, "open failed (%d)\n", err); return 1; }
    stb_vorbis_info info = stb_vorbis_get_info(v);
    double secs = argc > 3 ? atof(argv[3]) : 1e9;
    long limit = (long)(secs * info.sample_rate);
    FILE* out = fopen(argv[2], "wb");
    if (!out) { fprintf(stderr, "can't write %s\n", argv[2]); return 1; }
    float buf[4096 * 2];
    long total = 0;
    for (;;) {
        int n = stb_vorbis_get_samples_float_interleaved(v, info.channels, buf, 4096 * info.channels);
        if (n <= 0) break;
        fwrite(buf, sizeof(float) * info.channels, n, out);
        total += n;
        if (total >= limit) break;
    }
    fclose(out);
    printf("%d Hz, %d ch, %ld frames\n", info.sample_rate, info.channels, total);
    stb_vorbis_close(v);
    return 0;
}
