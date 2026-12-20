// Plays speech faster without raising its pitch: short pieces of the audio are overlapped and
// cross-faded at the spot where they line up best (the "SOLA" method), skipping what's between.
#pragma once
#include <stdint.h>

typedef struct Stretch Stretch;

Stretch* st_new(void);
void st_free(Stretch* s);
// Set the audio format. Drops anything buffered.
void st_config(Stretch* s, int rate, int channels);
void st_reset(Stretch* s); // after a seek
// How many more input frames st_put will take right now.
int st_room(const Stretch* s);
void st_put(Stretch* s, const int16_t* in, int frames);
// Produce up to max_frames of output at `tempo` (1.0 .. 2.0). Returns frames written; 0 means
// it needs more input first.
int st_get(Stretch* s, float tempo, int16_t* out, int max_frames);
// Hand back buffered input unchanged (end of the file, or speed set back to normal).
int st_drain(Stretch* s, int16_t* out, int max_frames);
// Input frames taken in but not yet turned into output.
int st_buffered(const Stretch* s);

// Volume boost: make `count` samples louder, 100 (unchanged) to 200 percent. Peaks that would
// overshoot are rounded off smoothly instead of being chopped flat, which is what crackles.
void audio_boost(int16_t* samples, int count, int percent);
