#define COBJMACROS
#include "windows_internal.h"
#include <mmdeviceapi.h>
#include <audioclient.h>

/* WASAPI plays without gaps with a much shorter queue than the older waveOut functions,
 * so sounds are heard sooner. It stays with one device, though: when the player
 * connects headphones, the device has to be opened again. */

#define QUEUE_FRAMES 3840 /* 80 ms */

static const GUID enumerator_class = {0xbcde0395, 0xe52f, 0x467c, {0x8e, 0x3d, 0xc4, 0x57, 0x92, 0x91, 0x69, 0x2e}};
static const GUID enumerator_id = {0xa95664d2, 0x9614, 0x4f35, {0xa7, 0x46, 0xde, 0x8d, 0xb6, 0x36, 0x17, 0xe6}};
static const GUID client_id = {0x1cb9ad4c, 0xdbfa, 0x4c32, {0xb1, 0x78, 0xc2, 0xf5, 0x68, 0xa7, 0x03, 0xb2}};
static const GUID render_id = {0xf294acfc, 0x3146, 0x4483, {0xa7, 0xbf, 0xad, 0xdc, 0xa7, 0xc2, 0x60, 0xe2}};

static struct {
    IMMDeviceEnumerator *devices;
    IMMDevice *device;
    IAudioClient *client;
    IAudioRenderClient *render;
    wchar_t *id;     /* of the device */
    double look;     /* when to look which device the player uses now */
    bool com, playing;
} audio;

bool og_audio_open(void) {
    if (audio.client) return true;
    WAVEFORMATEX format;
    memset(&format, 0, sizeof(format));
    format.wFormatTag = WAVE_FORMAT_PCM;
    format.nChannels = 2;
    format.nSamplesPerSec = 48000;
    format.wBitsPerSample = 16;
    format.nBlockAlign = 4;
    format.nAvgBytesPerSec = 48000 * 4;
    audio.com = SUCCEEDED(CoInitializeEx(NULL, COINIT_MULTITHREADED));
    HRESULT r = CoCreateInstance(&enumerator_class, NULL, CLSCTX_ALL, &enumerator_id, (void **)&audio.devices);
    if (SUCCEEDED(r)) r = IMMDeviceEnumerator_GetDefaultAudioEndpoint(audio.devices, eRender, eConsole, &audio.device);
    if (SUCCEEDED(r)) r = IMMDevice_GetId(audio.device, &audio.id);
    if (SUCCEEDED(r)) r = IMMDevice_Activate(audio.device, &client_id, CLSCTX_ALL, NULL, (void **)&audio.client);
    /* Windows converts to the format of the device. Times are in units of 100 ns. */
    if (SUCCEEDED(r)) r = IAudioClient_Initialize(audio.client, AUDCLNT_SHAREMODE_SHARED,
        AUDCLNT_STREAMFLAGS_AUTOCONVERTPCM | AUDCLNT_STREAMFLAGS_SRC_DEFAULT_QUALITY,
        (REFERENCE_TIME)QUEUE_FRAMES * 10000000 / 48000, 0, &format, NULL);
    if (SUCCEEDED(r)) r = IAudioClient_GetService(audio.client, &render_id, (void **)&audio.render);
    audio.look = og_time() + 1;
    if (FAILED(r)) og_audio_close();
    return audio.client != NULL;
}

void og_audio_close(void) {
    if (audio.playing) IAudioClient_Stop(audio.client);
    if (audio.render) IAudioRenderClient_Release(audio.render);
    if (audio.client) IAudioClient_Release(audio.client);
    if (audio.device) IMMDevice_Release(audio.device);
    if (audio.devices) IMMDeviceEnumerator_Release(audio.devices);
    CoTaskMemFree(audio.id);
    if (audio.com) CoUninitialize();
    memset(&audio, 0, sizeof(audio));
}

/* Whether the player now listens to another device. */
static bool device_changed(void) {
    IMMDevice *device = NULL;
    wchar_t *id = NULL;
    if (FAILED(IMMDeviceEnumerator_GetDefaultAudioEndpoint(audio.devices, eRender, eConsole, &device))) return false;
    bool changed = SUCCEEDED(IMMDevice_GetId(device, &id)) && wcscmp(id, audio.id) != 0;
    CoTaskMemFree(id);
    IMMDevice_Release(device);
    return changed;
}

int og_audio_writable(void) {
    if (!audio.client) return 0;
    UINT32 queued = 0;
    double now = og_time();
    bool look = now >= audio.look;
    if (look) audio.look = now + 1;
    if ((look && device_changed()) || FAILED(IAudioClient_GetCurrentPadding(audio.client, &queued))) {
        og_audio_close();
        return 0;
    }
    return queued < QUEUE_FRAMES ? (int)(QUEUE_FRAMES - queued) : 0;
}

void og_audio_write(const int16_t *samples, int frames) {
    int room = og_audio_writable();
    if (!samples || frames <= 0 || room <= 0) return;
    UINT32 n = (UINT32)OG_MIN(frames, room);
    BYTE *to = NULL;
    HRESULT r = IAudioRenderClient_GetBuffer(audio.render, n, &to);
    if (SUCCEEDED(r)) {
        memcpy(to, samples, (size_t)n * 4);
        r = IAudioRenderClient_ReleaseBuffer(audio.render, n, 0);
    }
    if (SUCCEEDED(r) && !audio.playing) {
        r = IAudioClient_Start(audio.client);
        audio.playing = SUCCEEDED(r);
    }
    if (FAILED(r)) og_audio_close();
}
