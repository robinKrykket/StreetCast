#include "stretch.h"

#include <math.h>
#include <stdbool.h>
#include <stdlib.h>
#include <string.h>

#define CAP 12288    // input frames held
#define MAX_OVERLAP 512

struct Stretch {
	int rate, ch;
	int seq, seek, overlap; // frames: piece length, search range, cross-fade length
	int have;               // frames in `in`
	bool primed;            // `mid` holds the tail to cross-fade from
	float skip_frac;
	int16_t in[CAP * 2];
	int16_t mid[MAX_OVERLAP * 2];
	int16_t mid_mono[MAX_OVERLAP];
};

Stretch* st_new(void)
{
	Stretch* s = calloc(1, sizeof(*s));
	if (s) st_config(s, 44100, 2);
	return s;
}

void st_free(Stretch* s) { free(s); }

void st_reset(Stretch* s)
{
	s->have = 0;
	s->primed = false;
	s->skip_frac = 0;
}

void st_config(Stretch* s, int rate, int channels)
{
	s->rate = rate > 0 ? rate : 44100;
	s->ch = channels == 1 ? 1 : 2;
	// Sizes that suit speech: 40 ms pieces, 8 ms cross-fade, best match searched over 15 ms.
	s->seq = s->rate * 40 / 1000;
	s->overlap = s->rate * 8 / 1000;
	s->seek = s->rate * 15 / 1000;
	if (s->overlap > MAX_OVERLAP) s->overlap = MAX_OVERLAP;
	if (s->overlap < 16) s->overlap = 16;
	if (s->seq < s->overlap * 3) s->seq = s->overlap * 3;
	st_reset(s);
}

int st_room(const Stretch* s) { return CAP - s->have; }
int st_buffered(const Stretch* s) { return s->have; }

void st_put(Stretch* s, const int16_t* in, int frames)
{
	if (frames > CAP - s->have) frames = CAP - s->have;
	if (frames <= 0) return;
	memcpy(s->in + (size_t)s->have * (size_t)s->ch, in, (size_t)frames * (size_t)s->ch * sizeof(int16_t));
	s->have += frames;
}

static void consume(Stretch* s, int frames)
{
	if (frames >= s->have) {
		s->have = 0;
		return;
	}
	memmove(s->in, s->in + (size_t)frames * (size_t)s->ch, (size_t)(s->have - frames) * (size_t)s->ch * sizeof(int16_t));
	s->have -= frames;
}

static inline int mono_at(const Stretch* s, int frame)
{
	const int16_t* p = s->in + (size_t)frame * (size_t)s->ch;
	return s->ch == 2 ? (p[0] + p[1]) >> 1 : p[0];
}

// Where, within the search range, the input best continues the tail we cross-fade from.
static int best_offset(const Stretch* s)
{
	int best = 0;
	float best_score = -1e30f;
	// Every other offset and every other sample: plenty for speech and four times cheaper.
	for (int off = 0; off < s->seek; off += 2) {
		int64_t corr = 0, norm = 0;
		for (int i = 0; i < s->overlap; i += 2) {
			int v = mono_at(s, off + i);
			corr += (int64_t)v * s->mid_mono[i];
			norm += (int64_t)v * v;
		}
		float score = (float)corr / sqrtf((float)norm + 1.0f);
		if (score > best_score) {
			best_score = score;
			best = off;
		}
	}
	return best;
}

int st_get(Stretch* s, float tempo, int16_t* out, int max_frames)
{
	if (tempo < 1.0f) tempo = 1.0f;
	if (tempo > 2.0f) tempo = 2.0f;
	const int ch = s->ch, ov = s->overlap, step = s->seq - ov; // output frames per piece
	int produced = 0;
	for (;;) {
		float skip_f = s->skip_frac + tempo * (float)step;
		int skip = (int)skip_f;
		int need = s->seek + s->seq > skip ? s->seek + s->seq : skip;
		if (max_frames - produced < step || s->have < need) break;

		int off = 0;
		if (s->primed) {
			off = best_offset(s);
		} else {
			// The very first piece has nothing to fade from: start it as it is.
			memcpy(s->mid, s->in, (size_t)ov * (size_t)ch * sizeof(int16_t));
		}
		const int16_t* src = s->in + (size_t)off * (size_t)ch;
		int16_t* o = out + (size_t)produced * (size_t)ch;
		for (int i = 0; i < ov; i++)
			for (int c = 0; c < ch; c++)
				o[i * ch + c] = (int16_t)(((int)s->mid[i * ch + c] * (ov - i) + (int)src[i * ch + c] * i) / ov);
		memcpy(o + (size_t)ov * (size_t)ch, src + (size_t)ov * (size_t)ch, (size_t)(step - ov) * (size_t)ch * sizeof(int16_t));
		// What follows this piece is what the next one must blend into.
		const int16_t* tail = src + (size_t)step * (size_t)ch;
		memcpy(s->mid, tail, (size_t)ov * (size_t)ch * sizeof(int16_t));
		for (int i = 0; i < ov; i++) s->mid_mono[i] = (int16_t)(ch == 2 ? (tail[i * 2] + tail[i * 2 + 1]) >> 1 : tail[i]);
		s->primed = true;
		produced += step;
		s->skip_frac = skip_f - (float)skip;
		consume(s, skip);
	}
	return produced;
}

int st_drain(Stretch* s, int16_t* out, int max_frames)
{
	const int ch = s->ch, ov = s->overlap;
	if (s->primed && max_frames >= ov) {
		// Leaving fast playback: blend from the last stretched piece into the untouched audio at
		// the spot where they line up, so the join doesn't click. A scrap too short to blend
		// (the last few milliseconds of a file) is dropped.
		if (s->have < ov) s->have = 0;
		else if (s->have >= s->seek + ov) consume(s, best_offset(s));
	}
	if (s->primed && s->have >= ov && max_frames >= ov) {
		for (int i = 0; i < ov; i++)
			for (int c = 0; c < ch; c++)
				s->in[i * ch + c] = (int16_t)(((int)s->mid[i * ch + c] * (ov - i) + (int)s->in[i * ch + c] * i) / ov);
	}
	s->primed = false;
	s->skip_frac = 0;
	int n = s->have < max_frames ? s->have : max_frames;
	if (n > 0) {
		memcpy(out, s->in, (size_t)n * (size_t)ch * sizeof(int16_t));
		consume(s, n);
	}
	return n;
}

void audio_boost(int16_t* samples, int count, int percent)
{
	if (percent <= 100) return;
	if (percent > 200) percent = 200;
	// Below the knee the sound is simply multiplied. Above it, the overshoot is squeezed into
	// the headroom that is left: it approaches full scale but never reaches it.
	const int knee = 24000, room = 32767 - knee;
	for (int i = 0; i < count; i++) {
		int v = samples[i] * percent / 100;
		int a = v < 0 ? -v : v;
		if (a > knee) {
			int over = a - knee;
			a = knee + (int)((int64_t)room * over / (room + over));
			v = v < 0 ? -a : a;
		}
		samples[i] = (int16_t)v;
	}
}
