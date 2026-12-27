#include "windows_internal.h"
#include <mmsystem.h>

#define AUDIO_BUFFERS 4
#define AUDIO_FRAMES 960 /* 20 ms per buffer */

static struct {
    HWAVEOUT device;
    WAVEHDR headers[AUDIO_BUFFERS];
    int16_t samples[AUDIO_BUFFERS][AUDIO_FRAMES * 2];
    bool prepared[AUDIO_BUFFERS];
    bool queued[AUDIO_BUFFERS];
} audio;

bool og_audio_open(void) {
    if (audio.device) return true;
    WAVEFORMATEX fmt;
    memset(&fmt, 0, sizeof(fmt));
    fmt.wFormatTag = WAVE_FORMAT_PCM;
    fmt.nChannels = 2;
    fmt.nSamplesPerSec = 48000;
    fmt.wBitsPerSample = 16;
    fmt.nBlockAlign = 4;
    fmt.nAvgBytesPerSec = 48000 * 4;
    memset(&audio, 0, sizeof(audio));
    if (waveOutOpen(&audio.device, WAVE_MAPPER, &fmt, 0, 0, CALLBACK_NULL) != MMSYSERR_NOERROR) {
        audio.device = NULL;
        return false;
    }
    for (int i = 0; i < AUDIO_BUFFERS; i++) {
        audio.headers[i].lpData = (LPSTR)audio.samples[i];
        audio.headers[i].dwBufferLength = sizeof(audio.samples[i]);
        if (waveOutPrepareHeader(audio.device, &audio.headers[i], sizeof(WAVEHDR)) != MMSYSERR_NOERROR) {
            og_audio_close();
            return false;
        }
        audio.prepared[i] = true;
    }
    return true;
}

void og_audio_close(void) {
    if (!audio.device) return;
    waveOutReset(audio.device);
    for (int i = 0; i < AUDIO_BUFFERS; i++) {
        if (audio.prepared[i])
            waveOutUnprepareHeader(audio.device, &audio.headers[i], sizeof(WAVEHDR));
    }
    waveOutClose(audio.device);
    memset(&audio, 0, sizeof(audio));
}

static bool buffer_free(int i) {
    if (!audio.queued[i]) return true;
    if (audio.headers[i].dwFlags & WHDR_DONE) {
        audio.queued[i] = false;
        return true;
    }
    return false;
}

int og_audio_writable(void) {
    if (!audio.device) return 0;
    int frames = 0;
    for (int i = 0; i < AUDIO_BUFFERS; i++)
        if (buffer_free(i)) frames += AUDIO_FRAMES;
    return frames;
}

void og_audio_write(const int16_t *samples, int frames) {
    if (!audio.device || !samples || frames <= 0) return;
    int offset = 0;
    for (int i = 0; i < AUDIO_BUFFERS && offset < frames; i++) {
        if (!buffer_free(i)) continue;
        int n = OG_MIN(frames - offset, AUDIO_FRAMES);
        memcpy(audio.samples[i], samples + (size_t)offset * 2, (size_t)n * 2 * sizeof(int16_t));
        audio.headers[i].dwBufferLength = (DWORD)(n * 4);
        if (waveOutWrite(audio.device, &audio.headers[i], sizeof(WAVEHDR)) != MMSYSERR_NOERROR) {
            og_audio_close();
            return;
        }
        audio.queued[i] = true;
        offset += n;
    }
}
