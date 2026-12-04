/*
 * The Sonica engine's C interface: what the platform glue calls. Kotlin on Android (through JNI), Swift on the
 * iPhone and JavaScript on the web all use these same functions, so every platform drives the same engine the
 * same way. It grows stage by stage (player, Automix, DJ Deck, library); for now it is the sound chain.
 */
#ifndef SONICA_H
#define SONICA_H

/* Outside extern "C": emscripten.h declares C++ templates. */
#if defined(__EMSCRIPTEN__)
#include <emscripten/emscripten.h>
#endif

#ifdef __cplusplus
extern "C" {
#endif

#if defined(__EMSCRIPTEN__)
#define SONICA_API EMSCRIPTEN_KEEPALIVE
#elif defined(_WIN32)
#if defined(SONICA_SHARED_BUILD)
#define SONICA_API __declspec(dllexport)
#else
#define SONICA_API
#endif
#else
#define SONICA_API __attribute__((visibility("default")))
#endif

/** "0.1.0" */
SONICA_API const char* sonica_version(void);

/* ---------------------------------------------------------------- sound settings */

#define SONICA_MAX_BANDS 32

typedef struct sonica_sound_settings {
    int eq_on;
    int band_count;                  /* how many of bands/freqs/qs are used: 10, 15 or 31 */
    float bands[SONICA_MAX_BANDS];   /* dB */
    float freqs[SONICA_MAX_BANDS];   /* Hz */
    float qs[SONICA_MAX_BANDS];
    float bass, treble, preamp;      /* dB */
    int auto_headroom;               /* "Prevent clipping" */
    float replay_gain_db;
    int mono;
    float balance;                   /* -1 left .. 0 centre .. 1 right */
    float width;                     /* 0 mono .. 1 as recorded .. 2 extra wide */
    int crossfeed;
    float vocals;                    /* karaoke stems: 0 gone .. 1 as recorded */
    int bit_perfect;
} sonica_sound_settings;

/** The defaults: EQ off, 10 flat bands at the standard frequencies, Prevent clipping on. */
SONICA_API void sonica_settings_default(sonica_sound_settings* s);
/** Sets the EQ layout (10, 15 or 31 bands, standard frequencies and widths) and loads built-in preset number
 *  preset (0 .. sonica_preset_count()-1), stretched to that layout. Returns 0, or -1 for a bad preset/layout. */
SONICA_API int sonica_settings_preset(sonica_sound_settings* s, int preset, int band_count);

SONICA_API int sonica_preset_count(void);
SONICA_API const char* sonica_preset_name(int preset);
SONICA_API const char* sonica_preset_group(int preset);

/** How far Prevent clipping turns the sound down for these settings (0 or negative dB). */
SONICA_API float sonica_guard_db(const sonica_sound_settings* s, double sample_rate);

/* ---------------------------------------------------------------- the sound chain */

typedef struct sonica_chain sonica_chain;

SONICA_API sonica_chain* sonica_chain_new(void);
SONICA_API void sonica_chain_free(sonica_chain* c);
SONICA_API void sonica_chain_configure(sonica_chain* c, const sonica_sound_settings* s, double sample_rate);
/** frames frames of in_channels-channel interleaved floats from in to out (out may be in when the channel count
 *  stays the same). Returns the output's channel count: 2 for 4-channel karaoke stems, else in_channels. */
SONICA_API int sonica_chain_process(sonica_chain* c, const float* in, int in_channels, int frames, float* out);
/** 1 when the last sonica_chain_process changed the sound: going back to whole numbers then needs dither. */
SONICA_API int sonica_chain_altered(const sonica_chain* c);
/** Makes the Automix echo's memory now (1.5 MB), off the audio thread. */
SONICA_API void sonica_chain_prepare_fx(sonica_chain* c);
/** Nothing to do for this many channels: samples can go through untouched (bit-perfect). */
SONICA_API int sonica_chain_is_transparent(const sonica_chain* c, int channels);
/** Forget the filters' memory (after a seek, or a song that doesn't follow on). */
SONICA_API void sonica_chain_flush(sonica_chain* c);
/** Automix transition effects: bass cut 0..1, high-pass Hz (0 off), echo send 0..1, echo time ms, dry 0..1. */
SONICA_API void sonica_chain_set_fx(sonica_chain* c, float low_cut, float highpass_hz, float echo_send, float echo_ms, float dry);

#ifdef __cplusplus
}
#endif

#endif /* SONICA_H */
