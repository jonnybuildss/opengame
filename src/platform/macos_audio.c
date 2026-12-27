#include "internal.h"
#include <AudioToolbox/AudioToolbox.h>
#include <pthread.h>

#define AUDIO_BUFFERS 4
#define AUDIO_FRAMES 960

static struct {
    AudioQueueRef queue;
    AudioQueueBufferRef buffers[AUDIO_BUFFERS];
    bool busy[AUDIO_BUFFERS];
    bool running;
} audio;

static pthread_mutex_t audio_lock = PTHREAD_MUTEX_INITIALIZER;

static void audio_callback(void *user, AudioQueueRef queue, AudioQueueBufferRef buffer) {
    (void)user;
    (void)queue;
    pthread_mutex_lock(&audio_lock);
    for (int i = 0; i < AUDIO_BUFFERS; i++) {
        if (audio.buffers[i] == buffer) audio.busy[i] = false;
    }
    pthread_mutex_unlock(&audio_lock);
}

bool og_audio_open(void) {
    if (audio.queue) return true;
    AudioStreamBasicDescription fmt;
    memset(&fmt, 0, sizeof(fmt));
    fmt.mSampleRate = 48000;
    fmt.mFormatID = kAudioFormatLinearPCM;
    fmt.mFormatFlags = kLinearPCMFormatFlagIsSignedInteger | kAudioFormatFlagIsPacked;
    fmt.mBytesPerPacket = 4;
    fmt.mFramesPerPacket = 1;
    fmt.mBytesPerFrame = 4;
    fmt.mChannelsPerFrame = 2;
    fmt.mBitsPerChannel = 16;
    memset(&audio, 0, sizeof(audio));
    if (AudioQueueNewOutput(&fmt, audio_callback, NULL, NULL, NULL, 0, &audio.queue) != noErr) {
        audio.queue = NULL;
        return false;
    }
    for (int i = 0; i < AUDIO_BUFFERS; i++) {
        if (AudioQueueAllocateBuffer(audio.queue, AUDIO_FRAMES * 4, &audio.buffers[i]) != noErr) {
            og_audio_close();
            return false;
        }
    }
    return true;
}

void og_audio_close(void) {
    if (!audio.queue) return;
    AudioQueueStop(audio.queue, true);
    AudioQueueDispose(audio.queue, true);
    pthread_mutex_lock(&audio_lock);
    memset(&audio, 0, sizeof(audio));
    pthread_mutex_unlock(&audio_lock);
}

int og_audio_writable(void) {
    if (!audio.queue) return 0;
    int frames = 0;
    pthread_mutex_lock(&audio_lock);
    for (int i = 0; i < AUDIO_BUFFERS; i++)
        if (!audio.busy[i]) frames += AUDIO_FRAMES;
    pthread_mutex_unlock(&audio_lock);
    return frames;
}

void og_audio_write(const int16_t *samples, int frames) {
    if (!audio.queue || !samples || frames <= 0) return;
    int offset = 0;
    bool failed = false;
    for (int i = 0; i < AUDIO_BUFFERS && offset < frames; i++) {
        pthread_mutex_lock(&audio_lock);
        bool free_buffer = !audio.busy[i];
        if (free_buffer) audio.busy[i] = true;
        pthread_mutex_unlock(&audio_lock);
        if (!free_buffer) continue;

        int n = OG_MIN(frames - offset, AUDIO_FRAMES);
        AudioQueueBufferRef b = audio.buffers[i];
        memcpy(b->mAudioData, samples + (size_t)offset * 2, (size_t)n * 4);
        b->mAudioDataByteSize = (UInt32)(n * 4);
        if (AudioQueueEnqueueBuffer(audio.queue, b, 0, NULL) != noErr) {
            failed = true;
            break;
        }
        offset += n;
    }
    if (!failed && offset > 0) {
        UInt32 running = 0, size = sizeof(running);
        /* Restart playback if the queue stopped after an underrun. */
        OSStatus status = AudioQueueGetProperty(audio.queue, kAudioQueueProperty_IsRunning, &running, &size);
        if (status != noErr || !running) {
            if (AudioQueueStart(audio.queue, NULL) != noErr) failed = true;
        }
    }
    if (failed) og_audio_close();
}
