#pragma once
#include <stdint.h>

#if defined(_WIN32) && defined(SMRTC_BUILD)
#define SMRTC_API __declspec(dllexport)
#else
#define SMRTC_API
#endif
#ifdef __cplusplus
extern "C" {
#endif

/* ABI v1: all strings/buffers are borrowed only for the duration of a call.
 * Callbacks run on SDK/worker threads; they must not call destroy or block.
 * destroy joins all callbacks. No C++/Qt allocation crosses this boundary. */
typedef struct smrtc_context smrtc_context;
enum smrtc_state { SMRTC_CONNECTED = 1, SMRTC_PUBLISHING = 2,
                   SMRTC_STOPPED_PUBLISHING = 3, SMRTC_ERROR = 4, SMRTC_CLOSED = 5 };
typedef struct smrtc_callbacks {
    void *user;
    void (*state)(void *, int state, const char *message);
    void (*video)(void *, const char *identity, const uint8_t *rgba,
                  int width, int height, int stride, int64_t timestamp_us);
    void (*audio)(void *, const char *identity, const int16_t *pcm,
                  int samples_per_channel, int sample_rate, int channels);
    void (*removed)(void *, const char *identity);
} smrtc_callbacks;
typedef struct smrtc_options { int width, height, fps, bitrate; } smrtc_options;

SMRTC_API uint32_t smrtc_abi_version(void);
SMRTC_API smrtc_context *smrtc_create(const char *url, const char *token,
                                     smrtc_options options, smrtc_callbacks callbacks);
SMRTC_API void smrtc_destroy(smrtc_context *context);
SMRTC_API void smrtc_set_media(smrtc_context *, int publish, int audio, int video);
SMRTC_API void smrtc_video(smrtc_context *, const uint8_t *rgba, int width,
                          int height, int stride, int64_t timestamp_us);
/* Exactly 480 mono S16 samples at 48 kHz (10 ms). Excess queued audio is dropped. */
SMRTC_API void smrtc_audio(smrtc_context *, const int16_t *pcm, int samples);
#ifdef __cplusplus
}
#endif
