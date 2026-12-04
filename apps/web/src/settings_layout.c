/*
 * The layout of sonica_sound_settings, read by the AudioWorklet (sonica-worklet.js) at start-up.
 *
 * JavaScript writes the settings straight into the struct in wasm memory. Instead of copying the offsets into the
 * JavaScript by hand (where they could silently drift from sonica.h), the worklet asks this table for every
 * field's name, offset, type and length. The compiler fills the table in (offsetof, sizeof, _Generic), and the
 * static checks below stop the build if a field is added to sonica.h but not listed here, or changes type.
 */
#include <stddef.h>

#include "sonica/sonica.h"

/* Every field of sonica_sound_settings, in order. Add new ones here too (the size check below insists). */
#define SONICA_SETTINGS_FIELDS(X) \
    X(eq_on)                      \
    X(band_count)                 \
    X(bands)                      \
    X(freqs)                      \
    X(qs)                         \
    X(bass)                       \
    X(treble)                     \
    X(preamp)                     \
    X(auto_headroom)              \
    X(replay_gain_db)             \
    X(mono)                       \
    X(balance)                    \
    X(width)                      \
    X(crossfeed)                  \
    X(vocals)                     \
    X(bit_perfect)

#define FIELD(name) (((const sonica_sound_settings*)0)->name)

/* 'i' = 32-bit int, 'f' = 32-bit float (for arrays: of the elements). Anything else stops the build. */
#define KIND(name) _Generic(FIELD(name), int: 'i', float: 'f', int*: 'i', float*: 'f', const int*: 'i', const float*: 'f')

_Static_assert(sizeof(int) == 4 && sizeof(float) == 4, "the worklet reads 32-bit ints and floats");

#define CHECK_FIELD(name) \
    _Static_assert(sizeof(FIELD(name)) % 4 == 0, #name ": not made of 32-bit values"); \
    _Static_assert(offsetof(sonica_sound_settings, name) % 4 == 0, #name ": not 4-byte aligned");
SONICA_SETTINGS_FIELDS(CHECK_FIELD)

#define ADD_SIZE(name) +sizeof(FIELD(name))
_Static_assert((0 SONICA_SETTINGS_FIELDS(ADD_SIZE)) == sizeof(sonica_sound_settings),
               "sonica_sound_settings changed: list every field in SONICA_SETTINGS_FIELDS");

typedef struct {
    const char* name;
    int offset;
    int kind;
    int length;
} field_info;

#define ENTRY(name) {#name, (int)offsetof(sonica_sound_settings, name), KIND(name), (int)(sizeof(FIELD(name)) / 4)},
static const field_info kFields[] = {SONICA_SETTINGS_FIELDS(ENTRY)};
#define FIELD_COUNT ((int)(sizeof kFields / sizeof kFields[0]))

static const field_info* field_at(int i) { return i >= 0 && i < FIELD_COUNT ? &kFields[i] : NULL; }

/** sizeof(sonica_sound_settings): how much to malloc. */
SONICA_API int sonica_web_settings_size(void) { return (int)sizeof(sonica_sound_settings); }
SONICA_API int sonica_web_field_count(void) { return FIELD_COUNT; }
/** The C name ("replay_gain_db"); the worklet accepts it as camelCase ("replayGainDb"). */
SONICA_API const char* sonica_web_field_name(int i) { return field_at(i) ? field_at(i)->name : ""; }
/** Byte offset from the start of the struct, or -1. */
SONICA_API int sonica_web_field_offset(int i) { return field_at(i) ? field_at(i)->offset : -1; }
/** 'i' (int32) or 'f' (float32), or 0. */
SONICA_API int sonica_web_field_kind(int i) { return field_at(i) ? field_at(i)->kind : 0; }
/** 1 for a single value, SONICA_MAX_BANDS for the band arrays, 0 for a bad index. */
SONICA_API int sonica_web_field_length(int i) { return field_at(i) ? field_at(i)->length : 0; }
