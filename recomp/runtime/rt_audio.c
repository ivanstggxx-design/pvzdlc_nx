/* rt_audio.c: the software mixer behind DirectSound and BASS.
 *
 * Voices play either PCM that lives in guest memory (DirectSound buffers,
 * which the game fills itself) or a decoder callback (BASS streams). The
 * platform layer calls rt_audio_mix() for 44.1 kHz stereo s16 output. */
#include <math.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

#include "rt_audio.h"

static RtVoice voices[RT_MAX_VOICES];
static pthread_mutex_t lock = PTHREAD_MUTEX_INITIALIZER;
static float master = 1.0f;

/* Aggregated in the SDL audio callback; consumed and logged by rt_audio_diag_poll(). */
static float diag_peak;
static uint64_t diag_clipped, diag_frames, diag_callbacks;
static uint64_t diag_slow_callbacks, diag_max_wait_us, diag_max_mix_us;
static uint64_t diag_max_hold_us;
static const char *diag_max_hold_tag;
static uint64_t diag_slow_voice_calls, diag_max_voice_us;
static int diag_max_voice_index, diag_max_voice_source;
static uint64_t diag_max_tag_wait_us;
static const char *diag_max_tag_wait_tag;
static uint64_t diag_decode_slow_calls[RT_MAX_VOICES];
static uint64_t diag_decode_max_us[RT_MAX_VOICES];
static uint64_t diag_decode_frames[RT_MAX_VOICES];
static uint64_t diag_decode_empty[RT_MAX_VOICES];
static __thread const char *audio_lock_tag;
static __thread uint64_t audio_lock_started_us;

static uint64_t audio_now_us(void)
{
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (uint64_t)ts.tv_sec * 1000000ull + (uint64_t)ts.tv_nsec / 1000ull;
}

void rt_audio_lock(void) { pthread_mutex_lock(&lock); }
void rt_audio_lock_tag(const char *tag)
{
    uint64_t wait_started_us = audio_now_us();
    pthread_mutex_lock(&lock);
    uint64_t waited_us = audio_now_us() - wait_started_us;
    if (waited_us > diag_max_tag_wait_us) {
        diag_max_tag_wait_us = waited_us;
        diag_max_tag_wait_tag = tag;
    }
    audio_lock_tag = tag;
    audio_lock_started_us = audio_now_us();
}
void rt_audio_unlock(void)
{
    if (audio_lock_tag) {
        uint64_t held_us = audio_now_us() - audio_lock_started_us;
        if (held_us > diag_max_hold_us) {
            diag_max_hold_us = held_us;
            diag_max_hold_tag = audio_lock_tag;
        }
        audio_lock_tag = NULL;
        audio_lock_started_us = 0;
    }
    pthread_mutex_unlock(&lock);
}

RtVoice *rt_voice_new(void)
{
    rt_audio_lock();
    for (int i = 0; i < RT_MAX_VOICES; i++) {
        if (!voices[i].used) {
            memset(&voices[i], 0, sizeof voices[i]);
            voices[i].used = 1;
            voices[i].vol = 1.0f;
            voices[i].pan_l = voices[i].pan_r = 1.0f;
            rt_audio_unlock();
            return &voices[i];
        }
    }
    rt_audio_unlock();
    static int warned;
    if (!warned++) rt_log("[audio] out of mixer voices (%d)\n", RT_MAX_VOICES);
    return NULL;
}

void rt_voice_free(RtVoice *v)
{
    rt_audio_lock();
    if (v->free_ud) v->free_ud(v->ud);
    memset(v, 0, sizeof *v);
    rt_audio_unlock();
}

void rt_audio_set_master(float v)
{
    if (!(v >= 0.0f)) v = 0.0f;
    if (v > 1.0f) v = 1.0f;
    rt_audio_lock();
    master = v;
    rt_audio_unlock();
}

float rt_audio_get_master(void)
{
    rt_audio_lock();
    float v = master;
    rt_audio_unlock();
    return v;
}

/* DirectSound units: hundredths of a dB */
float rt_db_to_gain(int32_t hundredths_db)
{
    if (hundredths_db <= -10000) return 0.0f;
    if (hundredths_db >= 0) return 1.0f;
    return powf(10.0f, (float)hundredths_db / 2000.0f);
}

static inline float pcm_sample(const RtVoice *v, uint32_t frame, int ch)
{
    const uint8_t *p = v->pcm + (size_t)frame * (size_t)v->block;
    if (v->channels == 1) ch = 0;
    if (v->bits == 16) {
        int16_t s;
        memcpy(&s, p + 2 * ch, 2);
        return (float)s;
    }
    return ((float)p[ch] - 128.0f) * 256.0f;
}

static void mix_voice(RtVoice *v, float *acc, int frames)
{
    if (v->slide_left > 0) {
        int n = frames < v->slide_left ? frames : v->slide_left;
        v->vol += (v->slide_to - v->vol) * (float)n / (float)v->slide_left;
        v->slide_left -= n;
        if (!v->slide_left && v->slide_stop) {
            v->playing = 0;
            v->finished = 1;
            return;
        }
    }
    float gl = v->vol * v->pan_l * master, gr = v->vol * v->pan_r * master;
    if (v->decode) {
        /* streaming source: decoder delivers 44.1 kHz stereo s16 */
        int16_t tmp[2048 * 2];
        int done = 0;
        while (done < frames) {
            int want = frames - done > 2048 ? 2048 : frames - done;
            uint64_t decode_started_us = audio_now_us();
            int got = v->decode(v->ud, tmp, want);
            uint64_t decode_us = audio_now_us() - decode_started_us;
            int voice_index = (int)(v - voices);
            if (voice_index >= 0 && voice_index < RT_MAX_VOICES) {
                if (decode_us > diag_decode_max_us[voice_index]) diag_decode_max_us[voice_index] = decode_us;
                if (decode_us > 2000ull) diag_decode_slow_calls[voice_index]++;
                if (got > 0) diag_decode_frames[voice_index] += (uint64_t)got;
                else diag_decode_empty[voice_index]++;
            }
            if (got <= 0) {
                if (v->loop && v->rewind && v->rewind(v->ud)) continue;
                v->playing = 0;
                v->finished = 1;
                return;
            }
            /* A muted streaming voice must still decode to keep its timeline in sync,
             * but it does not need per-sample gain/mix work. */
            if (gl != 0.0f || gr != 0.0f) {
                for (int i = 0; i < got; i++) {
                    acc[2 * (done + i)] += (float)tmp[2 * i] * gl;
                    acc[2 * (done + i) + 1] += (float)tmp[2 * i + 1] * gr;
                }
            }
            done += got;
        }
        return;
    }
    if (!v->pcm || !v->bytes || !v->block) {
        v->playing = 0;
        return;
    }
    uint32_t nframes = v->bytes / v->block;
    uint32_t loop_start = v->loop_start < nframes ? v->loop_start : 0;
    uint32_t loop_end = v->loop_end > loop_start && v->loop_end <= nframes ? v->loop_end : nframes;
    double step = (double)(v->freq ? v->freq : v->rate) / RT_AUDIO_RATE;
    for (int i = 0; i < frames; i++) {
        if (v->loop && v->pos >= loop_end) {
            uint32_t span = loop_end - loop_start;
            v->pos = loop_start + (span ? fmod(v->pos - loop_start, (double)span) : 0.0);
        } else if (v->pos >= nframes) {
            v->playing = 0;
            v->finished = 1;
            v->pos = 0;
            return;
        }
        uint32_t f = (uint32_t)v->pos;
        acc[2 * i] += pcm_sample(v, f, 0) * gl;
        acc[2 * i + 1] += pcm_sample(v, f, 1) * gr;
        v->pos += step;
    }
}

void rt_audio_mix(int16_t *out, int frames)
{
    float acc[4096 * 2];
    while (frames > 0) {
        int n = frames > 4096 ? 4096 : frames;
        memset(acc, 0, sizeof(float) * 2 * (size_t)n);
        uint64_t t0 = audio_now_us();
        rt_audio_lock();
        uint64_t t1 = audio_now_us();
        for (int k = 0; k < RT_MAX_VOICES; k++) {
            if (voices[k].used && voices[k].playing && !voices[k].paused) {
                uint64_t voice_start = audio_now_us();
                mix_voice(&voices[k], acc, n);
                uint64_t voice_us = audio_now_us() - voice_start;
                if (voice_us > 2000ull) diag_slow_voice_calls++;
                if (voice_us > diag_max_voice_us) {
                    diag_max_voice_us = voice_us;
                    diag_max_voice_index = k;
                    diag_max_voice_source = voices[k].diag_source;
                }
            }
        }
        /* Cheap callback-side counters only: all formatting and logging happens on the game thread. */
        float peak = 0.0f;
        uint64_t clipped = 0;
        for (int i = 0; i < 2 * n; i++) {
            float a = fabsf(acc[i]);
            if (a > peak) peak = a;
            if (a > 32767.0f) clipped++;
        }
        uint64_t t2 = audio_now_us();
        uint64_t wait_us = t1 - t0;
        uint64_t mix_us = t2 - t1;
        if (wait_us > diag_max_wait_us) diag_max_wait_us = wait_us;
        if (mix_us > diag_max_mix_us) diag_max_mix_us = mix_us;
        if (wait_us + mix_us > 10000ull) diag_slow_callbacks++;
        if (peak > diag_peak) diag_peak = peak;
        diag_clipped += clipped;
        diag_frames += (uint64_t)n;
        diag_callbacks++;
        rt_audio_unlock();
        for (int i = 0; i < 2 * n; i++) {
            float s = acc[i];
            out[i] = (int16_t)(s > 32767.f ? 32767 : s < -32768.f ? -32768 : s);
        }
        out += 2 * n;
        frames -= n;
    }
}


/* Called from the host/game thread, never from the real-time SDL audio callback. */
void rt_audio_diag_poll(void)
{
    typedef struct {
        int index, stream, loop, bits, channels, source, source_channels;
        uint32_t handle, rate, freq, bytes, block, source_rate;
        double pos;
        float vol, pan_l, pan_r;
    } VoiceSnapshot;
    typedef struct {
        uint32_t handle;
        uint64_t slow_calls, max_us, frames, empty;
    } DecodeSnapshot;
    static uint64_t last_report_us;
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    uint64_t now = (uint64_t)ts.tv_sec * 1000000ull + (uint64_t)ts.tv_nsec / 1000ull;
    if (last_report_us && now - last_report_us < 1000000ull) return;
    last_report_us = now;

    VoiceSnapshot snapshots[16];
    DecodeSnapshot decode_snapshots[RT_MAX_VOICES];
    int active = 0, saved = 0, decode_saved = 0;
    float peak;
    uint64_t clipped, mixed_frames, callbacks;
    uint64_t slow_callbacks, max_wait_us, max_mix_us, max_hold_us;
    uint64_t slow_voice_calls, max_voice_us, max_tag_wait_us;
    const char *max_tag_wait_tag;
    int max_voice_index, max_voice_source;
    const char *max_hold_tag;
    rt_audio_lock();
    for (int i = 0; i < RT_MAX_VOICES; i++) {
        RtVoice *v = &voices[i];
        if (!v->used || !v->playing || v->paused) continue;
        active++;
        if (saved < (int)(sizeof snapshots / sizeof snapshots[0])) {
            VoiceSnapshot *s = &snapshots[saved++];
            s->index = i;
            s->stream = v->decode != NULL;
            s->source = v->diag_source;
            s->handle = v->diag_handle;
            s->source_rate = v->diag_rate;
            s->source_channels = v->diag_channels;
            s->loop = v->loop;
            s->bits = v->bits;
            s->channels = v->channels;
            s->rate = v->rate;
            s->freq = v->freq;
            s->bytes = v->bytes;
            s->block = v->block;
            s->pos = v->pos;
            s->vol = v->vol;
            s->pan_l = v->pan_l;
            s->pan_r = v->pan_r;
        }
    }
    peak = diag_peak;
    clipped = diag_clipped;
    mixed_frames = diag_frames;
    callbacks = diag_callbacks;
    slow_callbacks = diag_slow_callbacks;
    max_wait_us = diag_max_wait_us;
    max_mix_us = diag_max_mix_us;
    max_hold_us = diag_max_hold_us;
    max_hold_tag = diag_max_hold_tag;
    max_tag_wait_us = diag_max_tag_wait_us;
    max_tag_wait_tag = diag_max_tag_wait_tag;
    for (int i = 0; i < RT_MAX_VOICES; i++) {
        if (voices[i].used && voices[i].diag_source == 2 &&
            (diag_decode_slow_calls[i] || diag_decode_max_us[i] || diag_decode_empty[i])) {
            DecodeSnapshot *d = &decode_snapshots[decode_saved++];
            d->handle = voices[i].diag_handle;
            d->slow_calls = diag_decode_slow_calls[i];
            d->max_us = diag_decode_max_us[i];
            d->frames = diag_decode_frames[i];
            d->empty = diag_decode_empty[i];
        }
        diag_decode_slow_calls[i] = diag_decode_max_us[i] = 0;
        diag_decode_frames[i] = diag_decode_empty[i] = 0;
    }
    slow_voice_calls = diag_slow_voice_calls;
    max_voice_us = diag_max_voice_us;
    max_voice_index = diag_max_voice_index;
    max_voice_source = diag_max_voice_source;
    diag_peak = 0.0f;
    diag_clipped = diag_frames = diag_callbacks = 0;
    diag_slow_callbacks = diag_max_wait_us = diag_max_mix_us = 0;
    diag_max_hold_us = 0;
    diag_max_hold_tag = NULL;
    diag_max_tag_wait_us = 0;
    diag_max_tag_wait_tag = NULL;
    diag_slow_voice_calls = diag_max_voice_us = 0;
    diag_max_voice_index = diag_max_voice_source = -1;
    rt_audio_unlock();

    if (slow_callbacks) {
        rt_log("[audio] SLOW MIX: callbacks=%llu max_wait=%.2fms max_mix=%.2fms frames=%llu\\n",
               (unsigned long long)slow_callbacks, max_wait_us / 1000.0, max_mix_us / 1000.0,
               (unsigned long long)mixed_frames);
    }
    if (mixed_frames) {
        rt_log("[audio] LEVEL: peak=%.0f/32767 clipped=%llu frames=%llu mix_chunks=%llu\n",
               peak, (unsigned long long)clipped,
               (unsigned long long)mixed_frames, (unsigned long long)callbacks);
    }
    if (slow_voice_calls || max_voice_us > 2000ull) {
        rt_log("[audio] VOICE MIX: slow_calls=%llu max=%.2fms voice=%d source=%d (1=OGG,2=MO3)\\n",
               (unsigned long long)slow_voice_calls, max_voice_us / 1000.0,
               max_voice_index, max_voice_source);
    }
    if (max_tag_wait_us > 1000ull) {
        rt_log("[audio] LOCK WAIT: %s waited %.2fms\n",
               max_tag_wait_tag ? max_tag_wait_tag : "(unknown)", max_tag_wait_us / 1000.0);
    }
    if (max_hold_us > 1000ull) {
        rt_log("[audio] LOCK HOLDER: %s held %.2fms\n",
               max_hold_tag ? max_hold_tag : "(unknown)", max_hold_us / 1000.0);
    }
    for (int i = 0; i < decode_saved; i++) {
        const DecodeSnapshot *d = &decode_snapshots[i];
        rt_log("[audio] MO3 DECODE: handle=%05x slow_calls=%llu max=%.2fms frames=%llu empty=%llu\n",
               d->handle, (unsigned long long)d->slow_calls, d->max_us / 1000.0,
               (unsigned long long)d->frames, (unsigned long long)d->empty);
    }

    for (int i = 0; i < saved; i++) {
        const VoiceSnapshot *s = &snapshots[i];
    }
}
