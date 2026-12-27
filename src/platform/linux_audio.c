#include "internal.h"
#include <errno.h>

/* ALSA is loaded at runtime. Desktop sound servers such as PulseAudio and
 * PipeWire expose ALSA-compatible default devices. */
typedef struct _snd_pcm snd_pcm_t;

static struct {
    OgLib *lib;
    snd_pcm_t *pcm;
    int (*open)(snd_pcm_t **, const char *, int, int);
    int (*close)(snd_pcm_t *);
    int (*set_params)(snd_pcm_t *, int, int, unsigned, unsigned, int, unsigned);
    long (*writei)(snd_pcm_t *, const void *, unsigned long);
    long (*avail_update)(snd_pcm_t *);
    int (*recover)(snd_pcm_t *, int, int);
    int (*drop)(snd_pcm_t *);
    int (*start)(snd_pcm_t *);
    int (*state)(snd_pcm_t *);
} a;

enum { ALSA_PREPARED = 2, ALSA_XRUN = 4, ALSA_SUSPENDED = 7 };

bool og_audio_open(void) {
    if (a.pcm) return true;
    if (!a.lib) {
        a.lib = og_lib_open("libasound.so.2");
        if (!a.lib) a.lib = og_lib_open("libasound.so");
    }
    if (!a.lib) return false;
    OGP_LOAD_SYM(a.lib, a.open, "snd_pcm_open");
    OGP_LOAD_SYM(a.lib, a.close, "snd_pcm_close");
    OGP_LOAD_SYM(a.lib, a.set_params, "snd_pcm_set_params");
    OGP_LOAD_SYM(a.lib, a.writei, "snd_pcm_writei");
    OGP_LOAD_SYM(a.lib, a.avail_update, "snd_pcm_avail_update");
    OGP_LOAD_SYM(a.lib, a.recover, "snd_pcm_recover");
    OGP_LOAD_SYM(a.lib, a.drop, "snd_pcm_drop");
    OGP_LOAD_SYM(a.lib, a.start, "snd_pcm_start");
    OGP_LOAD_SYM(a.lib, a.state, "snd_pcm_state");
    if (!a.open || !a.close || !a.set_params || !a.writei || !a.avail_update ||
        !a.recover || !a.drop || !a.start || !a.state) {
        og_lib_close(a.lib);
        memset(&a, 0, sizeof(a));
        return false;
    }
    /* Playback, nonblocking, signed 16-bit little endian, interleaved. */
    if (a.open(&a.pcm, "default", 0, 1) < 0) {
        a.pcm = NULL;
        return false;
    }
    if (a.set_params(a.pcm, 2, 3, 2, 48000, 1, 80000) < 0) {
        og_audio_close();
        return false;
    }
    return true;
}

void og_audio_close(void) {
    if (!a.pcm) return;
    a.drop(a.pcm);
    a.close(a.pcm);
    a.pcm = NULL;
}

static bool recover(int err) {
    if (a.recover(a.pcm, err, 1) >= 0) return true;
    og_audio_close();
    return false;
}

int og_audio_writable(void) {
    if (!a.pcm) return 0;
    int state = a.state(a.pcm);
    if (state == ALSA_XRUN && !recover(-EPIPE)) return 0;
    if (state == ALSA_SUSPENDED && !recover(-ESTRPIPE)) return 0;
    long n = a.avail_update(a.pcm);
    if (n < 0) {
        if (!recover((int)n)) return 0;
        n = a.avail_update(a.pcm);
    }
    if (n <= 0) return 0;
    return n > INT_MAX ? INT_MAX : (int)n;
}

void og_audio_write(const int16_t *samples, int frames) {
    if (!a.pcm || !samples || frames <= 0) return;
    int available = og_audio_writable();
    int count = OG_MIN(frames, available);
    int offset = 0;
    while (offset < count) {
        long n = a.writei(a.pcm, samples + (size_t)offset * 2, (unsigned long)(count - offset));
        if (n == -EAGAIN) break;
        if (n == -EINTR) continue;
        if (n < 0) {
            (void)recover((int)n);
            break;
        }
        if (n == 0) break;
        offset += (int)n;
    }
    if (a.pcm && offset > 0 && a.state(a.pcm) == ALSA_PREPARED)
        (void)a.start(a.pcm);
}
