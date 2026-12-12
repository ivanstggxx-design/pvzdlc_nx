/* hle_fmod.c: HLE for the legacy FMOD 3.x API used by this game.
 *
 * FMUSIC tracker playback is implemented with the runtime's libopenmpt mixer
 * path. FSOUND sample and file-stream playback use the shared PCM mixer.
 * The remaining unverified exports stay explicit compatibility stubs.
 *
 * Export names include their exact x86 stdcall decoration: rt_hle_lookup()
 * compares function names case-sensitively.
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <limits.h>

#include "rt_audio.h"
#include "rt_vorbis.h"
#include "libopenmpt/libopenmpt.h"
#include "libopenmpt/libopenmpt_ext.h"

/* Log each unsupported FSOUND operation once, rather than flooding the log. */
#define FMOD_STUB(name, nargs, result) \
    HLE(name) { \
        static int logged; \
        if (!logged++) rt_log("[fmod] " #name " is a compatibility stub; audio may be silent\n"); \
        RET(nargs, result); \
    }

FMOD_STUB(FSOUND_SetBufferSize, 1, 1)
FMOD_STUB(FSOUND_SetHWND, 1, 1)


#undef FMOD_STUB


/* FMOD 3.x sample handles and channel voices. */
#define FMOD_SAMPLE_COUNT 256
#define FMOD_SAMPLE_BASE 0x30000u
#define FMOD_CHANNEL_COUNT 64
#define FMOD_STREAM_COUNT 64
#define FMOD_STREAM_BASE 0x40000u
typedef struct FmodVorbisStream FmodVorbisStream;
typedef struct {
    int used;
    uint8_t *pcm;
    FmodVorbisStream *vorbis;
    uint32_t guest_mem;
    uint32_t bytes, rate, mode;
    int bits, channels;
    uint32_t def_freq, def_vol, def_pan, def_pri;
    uint32_t loop_start, loop_end;
    char name[128];
} FmodSample;

#define FMOD_VORBIS_BUFFER 1024
struct FmodVorbisStream {
    stb_vorbis *vf;
    uint8_t *owned;
    uint32_t rate;
    int16_t buf[FMOD_VORBIS_BUFFER * 2];
    int have;
    double pos;
};
static FmodSample fmod_samples[FMOD_SAMPLE_COUNT];
static FmodSample fmod_streams[FMOD_STREAM_COUNT];
static RtVoice *fmod_channels[FMOD_CHANNEL_COUNT];
static uint32_t fmod_channel_sample[FMOD_CHANNEL_COUNT];
static int fmod_channels_max = 32;

static uint32_t fmod_be32(const uint8_t *p)
{
    return ((uint32_t)p[0] << 24) | ((uint32_t)p[1] << 16) | ((uint32_t)p[2] << 8) | p[3];
}
static uint16_t fmod_le16(const uint8_t *p) { return (uint16_t)(p[0] | ((uint16_t)p[1] << 8)); }
static uint32_t fmod_le32(const uint8_t *p)
{
    return (uint32_t)p[0] | ((uint32_t)p[1] << 8) | ((uint32_t)p[2] << 16) | ((uint32_t)p[3] << 24);
}
static int16_t fmod_mulaw(uint8_t u)
{
    u = (uint8_t)~u;
    int t = ((u & 15) << 3) + 0x84;
    t <<= (u & 0x70) >> 4;
    return (int16_t)((u & 0x80) ? (0x84 - t) : (t - 0x84));
}
static int fmod_decode_sample(const uint8_t *data, size_t len, FmodSample *out)
{
    if (len >= 4 && !memcmp(data, "OggS", 4)) {
        if (len > INT_MAX) return 0;
        int err = 0;
        stb_vorbis *vf = stb_vorbis_open_memory(data, (int)len, &err, NULL);
        if (!vf) return 0;
        stb_vorbis_info vi = stb_vorbis_get_info(vf);
        unsigned int frames = stb_vorbis_stream_length_in_samples(vf);
        if (!frames || !vi.sample_rate || frames > (64u * 1024u * 1024u) / 4u) {
            stb_vorbis_close(vf); return 0;
        }
        uint8_t *pcm = malloc((size_t)frames * 4u);
        if (!pcm) { stb_vorbis_close(vf); return 0; }
        unsigned int done = 0;
        while (done < frames) {
            int want = (int)((frames - done) > 4096u ? 4096u : frames - done);
            int got = stb_vorbis_get_samples_short_interleaved(vf, 2,
                (short *)(pcm + (size_t)done * 4u), want * 2);
            if (got <= 0) break;
            done += (unsigned int)got;
        }
        stb_vorbis_close(vf);
        if (!done) { free(pcm); return 0; }
        out->pcm = pcm; out->bytes = done * 4u; out->rate = vi.sample_rate;
        out->bits = 16; out->channels = 2;
        return 1;
    }
    /* Sun/NeXT AU; the bundled game's short effects are G.711 mu-law. */
    if (len >= 24 && fmod_be32(data) == 0x2e736e64u) {
        uint32_t off = fmod_be32(data + 4), size = fmod_be32(data + 8);
        uint32_t enc = fmod_be32(data + 12), rate = fmod_be32(data + 16);
        uint32_t ch = fmod_be32(data + 20);
        if (off > len || !rate || (ch != 1 && ch != 2)) return 0;
        if (size == 0xffffffffu || size > len - off) size = (uint32_t)(len - off);
        const uint8_t *src = data + off;
        if (enc == 1) {
            if (size > (64u * 1024u * 1024u) / 2u) return 0;
            uint8_t *pcm = malloc((size_t)size * 2u);
            if (!pcm) return 0;
            for (uint32_t i = 0; i < size; i++) {
                int16_t v = fmod_mulaw(src[i]); memcpy(pcm + (size_t)i * 2u, &v, 2);
            }
            out->pcm = pcm; out->bytes = size * 2u; out->rate = rate;
            out->bits = 16; out->channels = (int)ch; return 1;
        }
        if (enc == 2 || enc == 3) {
            int bits = enc == 2 ? 8 : 16;
            uint32_t blocksize = ch * (uint32_t)(bits / 8);
            if (!blocksize || size < blocksize) return 0;
            uint8_t *pcm = malloc(size);
            if (!pcm) return 0;
            if (enc == 2) for (uint32_t i = 0; i < size; i++) pcm[i] = (uint8_t)(src[i] + 128u);
            else for (uint32_t i = 0; i + 1 < size; i += 2) { pcm[i] = src[i+1]; pcm[i+1] = src[i]; }
            out->pcm = pcm; out->bytes = size - size % blocksize; out->rate = rate;
            out->bits = bits; out->channels = (int)ch; return 1;
        }
        return 0;
    }
    /* RIFF/WAVE integer PCM. */
    if (len >= 12 && !memcmp(data, "RIFF", 4) && !memcmp(data + 8, "WAVE", 4)) {
        uint16_t fmt = 0, ch = 0, bits = 0; uint32_t rate = 0, bytes = 0;
        const uint8_t *pcm = NULL; size_t pos = 12;
        while (pos + 8 <= len) {
            uint32_t n = fmod_le32(data + pos + 4); size_t start = pos + 8;
            if (n > len - start) break;
            if (!memcmp(data + pos, "fmt ", 4) && n >= 16) {
                fmt = fmod_le16(data + start); ch = fmod_le16(data + start + 2);
                rate = fmod_le32(data + start + 4); bits = fmod_le16(data + start + 14);
            } else if (!memcmp(data + pos, "data", 4)) { pcm = data + start; bytes = n; }
            pos = start + n + (n & 1u);
        }
        if (fmt != 1 || !pcm || !rate || (ch != 1 && ch != 2) || (bits != 8 && bits != 16)) return 0;
        uint32_t blocksize = (uint32_t)ch * (uint32_t)(bits / 8);
        bytes -= bytes % blocksize;
        if (!bytes) return 0;
        uint8_t *copy = malloc(bytes);
        if (!copy) return 0;
        memcpy(copy, pcm, bytes);
        out->pcm = copy; out->bytes = bytes; out->rate = rate;
        out->bits = bits; out->channels = ch; return 1;
    }
    return 0;
}
static int fmod_sample_index(uint32_t handle)
{
    if (handle < FMOD_SAMPLE_BASE || handle >= FMOD_SAMPLE_BASE + FMOD_SAMPLE_COUNT) return -1;
    int i = (int)(handle - FMOD_SAMPLE_BASE);
    return fmod_samples[i].used ? i : -1;
}
static void fmod_sample_clear(int i)
{
    if (fmod_samples[i].guest_mem) rt_vm_free(fmod_samples[i].guest_mem);
    else free(fmod_samples[i].pcm);
    memset(&fmod_samples[i], 0, sizeof fmod_samples[i]);
}

HLE(FSOUND_Init)
{
    uint32_t n = ARG(1);
    if (n < 1) n = 1;
    if (n > FMOD_CHANNEL_COUNT) n = FMOD_CHANNEL_COUNT;
    fmod_channels_max = (int)n;
    rt_log("[fmod] Init %u Hz, %u software channels\n", (unsigned)ARG(0), (unsigned)n);
    RET(3, 1);
}


static int fmod_stream_index(uint32_t handle)
{
    if (handle < FMOD_STREAM_BASE || handle >= FMOD_STREAM_BASE + FMOD_STREAM_COUNT) return -1;
    int i = (int)(handle - FMOD_STREAM_BASE);
    return fmod_streams[i].used ? i : -1;
}

static int fmod_read_source(uint32_t nameptr, uint32_t mode, uint32_t length,
                            uint8_t **raw, size_t *rawlen, char *name, size_t namecap)
{
    *raw = NULL;
    *rawlen = 0;
    if (mode & 0x8000u) {
        if (!nameptr || !length || length > 64u * 1024u * 1024u) return 0;
        *rawlen = length;
        *raw = malloc(*rawlen);
        if (!*raw) return 0;
        memcpy(*raw, G2H(nameptr), *rawlen);
        if (name && namecap) snprintf(name, namecap, "<memory>");
        return 1;
    }

    if (!nameptr || !name || !namecap) return 0;
    rt_a2u(nameptr, name, namecap);
    char host[2048];
    rt_host_path(name, host, sizeof host);
    FILE *file = fopen(host, "rb");
    if (!file) {
        rt_log("[fmod] can't open audio file %s\n", name);
        return 0;
    }
    if (fseek(file, 0, SEEK_END) != 0) { fclose(file); return 0; }
    long n = ftell(file);
    if (n <= 0 || n > (64L * 1024L * 1024L) ||
        fseek(file, 0, SEEK_SET) != 0) { fclose(file); return 0; }
    *rawlen = (size_t)n;
    *raw = malloc(*rawlen);
    if (!*raw) { fclose(file); return 0; }
    size_t got = fread(*raw, 1, *rawlen, file);
    fclose(file);
    if (got != *rawlen) {
        free(*raw);
        *raw = NULL;
        *rawlen = 0;
        return 0;
    }
    return 1;
}

static int fmod_vorbis_refill(FmodVorbisStream *st)
{
    if (st->have > 0) {
        st->buf[0] = st->buf[2 * (st->have - 1)];
        st->buf[1] = st->buf[2 * (st->have - 1) + 1];
        st->pos -= st->have - 1;
        st->have = 1;
    }
    int got = stb_vorbis_get_samples_short_interleaved(
        st->vf, 2, st->buf + 2 * st->have,
        (FMOD_VORBIS_BUFFER - st->have) * 2);
    if (got > 0) st->have += got;
    return got;
}

static int fmod_vorbis_decode(void *ud, int16_t *out, int frames)
{
    FmodVorbisStream *st = (FmodVorbisStream *)ud;
    if (st->rate == RT_AUDIO_RATE)
        return stb_vorbis_get_samples_short_interleaved(st->vf, 2, out, frames * 2);

    double step = (double)st->rate / RT_AUDIO_RATE;
    int done = 0;
    while (done < frames) {
        while ((int)st->pos + 1 >= st->have)
            if (fmod_vorbis_refill(st) <= 0) return done;
        int i = (int)st->pos;
        float t = (float)(st->pos - i);
        for (int ch = 0; ch < 2; ch++) {
            float a = st->buf[2 * i + ch];
            float b = st->buf[2 * (i + 1) + ch];
            out[2 * done + ch] = (int16_t)(a + (b - a) * t);
        }
        st->pos += step;
        done++;
    }
    return done;
}

static int fmod_vorbis_rewind(void *ud)
{
    FmodVorbisStream *st = (FmodVorbisStream *)ud;
    st->have = 0;
    st->pos = 0;
    return stb_vorbis_seek_start(st->vf);
}

static FmodVorbisStream *fmod_vorbis_open(uint8_t *owned, size_t len)
{
    if (!owned || !len || len > INT_MAX) return NULL;
    int error = 0;
    stb_vorbis *vf = stb_vorbis_open_memory(owned, (int)len, &error, NULL);
    if (!vf) return NULL;
    stb_vorbis_info info = stb_vorbis_get_info(vf);
    unsigned int total_frames = stb_vorbis_stream_length_in_samples(vf);
    if (!info.sample_rate || info.channels < 1 || !total_frames) {
        stb_vorbis_close(vf);
        return NULL;
    }
    FmodVorbisStream *st = calloc(1, sizeof *st);
    if (!st) {
        stb_vorbis_close(vf);
        return NULL;
    }
    st->vf = vf;
    st->owned = owned;
    st->rate = info.sample_rate;
    return st;
}

static void fmod_vorbis_free(FmodVorbisStream *st)
{
    if (!st) return;
    if (st->vf) stb_vorbis_close(st->vf);
    free(st->owned);
    free(st);
}

static int fmod_play_pcm(int32_t requested_channel, uint32_t token, FmodSample *p)
{
    RtVoice *voice = rt_voice_new();
    if (!voice) return -1;

    int ch = requested_channel, oldch = -1;
    rt_audio_lock();
    if (ch == -1) {
        ch = -1;
        for (int c = 0; c < fmod_channels_max; c++)
            if (!fmod_channels[c] || !fmod_channels[c]->playing || fmod_channels[c]->finished) {
                ch = c;
                break;
            }
    }
    if (ch >= 0 && ch < fmod_channels_max && fmod_channels[ch]) oldch = ch;
    else if (ch < 0 || ch >= fmod_channels_max) ch = -1;
    RtVoice *old = oldch >= 0 ? fmod_channels[oldch] : NULL;
    if (oldch >= 0) {
        fmod_channels[oldch] = NULL;
        fmod_channel_sample[oldch] = 0;
    }
    rt_audio_unlock();

    if (old) rt_voice_free(old);
    if (ch < 0) {
        rt_voice_free(voice);
        return -1;
    }

    rt_audio_lock();
    voice->pcm = p->pcm;
    voice->bytes = p->bytes;
    voice->decode = p->vorbis ? fmod_vorbis_decode : NULL;
    voice->rewind = p->vorbis ? fmod_vorbis_rewind : NULL;
    voice->ud = p->vorbis;
    voice->rate = p->rate;
    voice->freq = p->def_freq ? p->def_freq : p->rate;
    voice->bits = p->bits;
    voice->channels = p->channels;
    voice->block = (uint32_t)p->channels * (uint32_t)(p->bits / 8);
    voice->loop_start = p->loop_start;
    voice->loop_end = p->loop_end;
    voice->vol = (float)p->def_vol / 255.0f;
    voice->pan_l = p->def_pan > 128 ? (255.0f - (float)p->def_pan) / 127.0f : 1.0f;
    voice->pan_r = p->def_pan < 128 ? (float)p->def_pan / 128.0f : 1.0f;
    voice->loop = (p->mode & 0x6u) != 0;
    voice->playing = 1;
    fmod_channels[ch] = voice;
    fmod_channel_sample[ch] = token;
    rt_audio_unlock();
    return ch;
}

static void fmod_stop_token(uint32_t token)
{
    RtVoice *old[FMOD_CHANNEL_COUNT];
    int n = 0;
    rt_audio_lock();
    for (int ch = 0; ch < FMOD_CHANNEL_COUNT; ch++) {
        if (fmod_channels[ch] && fmod_channel_sample[ch] == token) {
            old[n++] = fmod_channels[ch];
            fmod_channels[ch] = NULL;
            fmod_channel_sample[ch] = 0;
        }
    }
    rt_audio_unlock();
    for (int i = 0; i < n; i++) rt_voice_free(old[i]);
}

HLE(FSOUND_Stream_OpenFile)
{
    uint32_t nameptr = ARG(0), mode = ARG(1), length = ARG(2);
    uint8_t *raw = NULL;
    size_t rawlen = 0;
    char name[1024] = "<memory>";
    if (!fmod_read_source(nameptr, mode, length, &raw, &rawlen, name, sizeof name))
        RET(3, 0);

    FmodSample stream;
    memset(&stream, 0, sizeof stream);
    int ok = 0;
    if (rawlen >= 4 && !memcmp(raw, "OggS", 4)) {
        stream.vorbis = fmod_vorbis_open(raw, rawlen);
        if (stream.vorbis) {
            raw = NULL;
            stream.rate = stream.vorbis->rate;
            stream.bits = 16;
            stream.channels = 2;
            ok = 1;
        }
    } else {
        ok = fmod_decode_sample(raw, rawlen, &stream);
    }
    free(raw);
    if (!ok) {
        rt_log("[fmod] Stream_OpenFile: unsupported/invalid %s (%lu bytes)\n",
               name, (unsigned long)rawlen);
        fmod_vorbis_free(stream.vorbis);
        free(stream.pcm);
        RET(3, 0);
    }
    stream.used = 1;
    stream.mode = mode;
    stream.def_freq = stream.rate;
    stream.def_vol = 255;
    stream.def_pan = 128;

    int slot = -1;
    rt_audio_lock();
    for (int i = 0; i < FMOD_STREAM_COUNT; i++) {
        if (!fmod_streams[i].used) { slot = i; fmod_streams[i] = stream; break; }
    }
    rt_audio_unlock();
    if (slot < 0) {
        fmod_vorbis_free(stream.vorbis);
        free(stream.pcm);
        RET(3, 0);
    }
    rt_log("[fmod] opened stream %s: %u Hz, %s decoder\n",
           name, stream.rate, stream.vorbis ? "Vorbis" : "PCM");
    RET(3, FMOD_STREAM_BASE + (uint32_t)slot);
}

HLE(FSOUND_Stream_Close)
{
    uint32_t handle = ARG(0);
    int i = fmod_stream_index(handle);
    if (i < 0) RET(1, 0);
    fmod_stop_token(handle);
    rt_audio_lock();
    fmod_vorbis_free(fmod_streams[i].vorbis);
    free(fmod_streams[i].pcm);
    memset(&fmod_streams[i], 0, sizeof fmod_streams[i]);
    rt_audio_unlock();
    RET(1, 1);
}

HLE(FSOUND_Stream_Play)
{
    uint32_t handle = ARG(1);
    int i = fmod_stream_index(handle);
    if (i < 0) RET(2, 0xffffffffu);
    int ch = fmod_play_pcm((int32_t)ARG(0), handle, &fmod_streams[i]);
    RET(2, ch < 0 ? 0xffffffffu : (uint32_t)ch);
}

HLE(FSOUND_Sample_Load)
{
    uint32_t index = ARG(0), nameptr = ARG(1), mode = ARG(2), memlen = ARG(3);
    uint8_t *raw = NULL;
    size_t rawlen = 0;
    char name[1024] = "<memory>";
    if (!fmod_read_source(nameptr, mode, memlen, &raw, &rawlen, name, sizeof name))
        RET(4, 0);

    FmodSample sample;
    memset(&sample, 0, sizeof sample);
    int ok = fmod_decode_sample(raw, rawlen, &sample);
    free(raw);
    if (!ok) {
        rt_log("[fmod] Sample_Load: unsupported/invalid %s (%lu bytes)\n",
               name, (unsigned long)rawlen);
        RET(4, 0);
    }
    sample.mode = mode;
    sample.def_freq = sample.rate;
    sample.def_vol = 255;
    sample.def_pan = 128;
    sample.def_pri = 0;
    strncpy(sample.name, name, sizeof sample.name - 1);

    int slot = -1;
    rt_audio_lock();
    if ((int32_t)index >= 0 && index < FMOD_SAMPLE_COUNT) {
        if (!fmod_samples[index].used) slot = (int)index;
    } else {
        for (int i = 0; i < FMOD_SAMPLE_COUNT; i++) {
            if (!fmod_samples[i].used) { slot = i; break; }
        }
    }
    if (slot >= 0) {
        sample.used = 1;
        fmod_samples[slot] = sample;
    }
    rt_audio_unlock();
    if (slot < 0) {
        free(sample.pcm);
        RET(4, 0);
    }

    uint32_t blocksize = (uint32_t)sample.channels * (uint32_t)(sample.bits / 8);
    rt_log("[fmod] loaded sample %s: %u Hz, %d-bit, %d ch, %u frames\n",
           name, sample.rate, sample.bits, sample.channels,
           blocksize ? sample.bytes / blocksize : 0);
    RET(4, FMOD_SAMPLE_BASE + (uint32_t)slot);
}

HLE(FSOUND_Sample_Alloc)
{
    int32_t index = (int32_t)ARG(0);
    uint32_t length = ARG(1), mode = ARG(2);
    int bits = (mode & 0x10u) ? 16 : 8;
    int channels = (mode & 0x40u) ? 2 : 1;
    if (!length || length > (64u * 1024u * 1024u) / (uint32_t)(channels * bits / 8))
        RET(7, 0);
    uint32_t bytes = length * (uint32_t)(channels * bits / 8);
    uint32_t mem = rt_vm_alloc(0, bytes);
    if (!mem) RET(7, 0);
    memset(G2H(mem), 0, bytes);

    FmodSample sample;
    memset(&sample, 0, sizeof sample);
    sample.used = 1;
    sample.guest_mem = mem;
    sample.pcm = G2H(mem);
    sample.bytes = bytes;
    sample.rate = ARG(3) ? ARG(3) : RT_AUDIO_RATE;
    sample.mode = mode;
    sample.bits = bits;
    sample.channels = channels;
    sample.def_freq = sample.rate;
    sample.def_vol = ARG(4) > 255 ? 255 : ARG(4);
    sample.def_pan = ARG(5) > 255 ? 255 : ARG(5);
    sample.def_pri = ARG(6);

    int slot = -1;
    rt_audio_lock();
    if (index >= 0 && index < FMOD_SAMPLE_COUNT) {
        if (!fmod_samples[index].used) slot = index;
    } else {
        for (int i = 0; i < FMOD_SAMPLE_COUNT; i++)
            if (!fmod_samples[i].used) { slot = i; break; }
    }
    if (slot >= 0) fmod_samples[slot] = sample;
    rt_audio_unlock();
    if (slot < 0) { rt_vm_free(mem); RET(7, 0); }
    rt_log("[fmod] allocated sample %u frames, %d-bit, %d ch at %u Hz\n",
           length, bits, channels, sample.rate);
    RET(7, FMOD_SAMPLE_BASE + (uint32_t)slot);
}

HLE(FSOUND_Sample_Lock)
{
    int i = fmod_sample_index(ARG(0));
    if (i < 0) RET(7, 0);
    FmodSample *p = &fmod_samples[i];
    uint32_t off = ARG(1), len = ARG(2);
    if (!p->bytes || len > p->bytes || off >= p->bytes) RET(7, 0);

    if (!p->guest_mem) {
        uint32_t mem = rt_vm_alloc(0, p->bytes);
        if (!mem) RET(7, 0);
        memcpy(G2H(mem), p->pcm, p->bytes);
        free(p->pcm);
        p->guest_mem = mem;
        p->pcm = G2H(mem);
    }
    uint32_t first = len;
    if (first > p->bytes - off) first = p->bytes - off;
    uint32_t second = len - first;
    if (ARG(3)) g_wr32(ARG(3), p->guest_mem + off);
    if (ARG(4)) g_wr32(ARG(4), second ? p->guest_mem : 0);
    if (ARG(5)) g_wr32(ARG(5), first);
    if (ARG(6)) g_wr32(ARG(6), second);
    RET(7, 1);
}

HLE(FSOUND_Sample_Unlock)
{
    (void)ARG(1); (void)ARG(2); (void)ARG(3); (void)ARG(4);
    RET(5, fmod_sample_index(ARG(0)) >= 0);
}

HLE(FSOUND_Sample_Free)
{
    int i = fmod_sample_index(ARG(0));
    if (i < 0) RET(1, 0);
    RtVoice *old[FMOD_CHANNEL_COUNT]; int count = 0;
    rt_audio_lock();
    for (int channel_index = 0; channel_index < FMOD_CHANNEL_COUNT; channel_index++) {
        if (fmod_channels[channel_index] && fmod_channel_sample[channel_index] == ARG(0)) {
            old[count++] = fmod_channels[channel_index];
            fmod_channels[channel_index] = NULL;
            fmod_channel_sample[channel_index] = 0;
        }
    }
    rt_audio_unlock();
    for (int c = 0; c < count; c++) rt_voice_free(old[c]);
    rt_audio_lock(); fmod_sample_clear(i); rt_audio_unlock();
    RET(1, 1);
}
HLE(FSOUND_Sample_SetLoopPoints)
{
    int i = fmod_sample_index(ARG(0));
    if (i < 0) RET(3, 0);

    FmodSample *sample = &fmod_samples[i];
    uint32_t block = (uint32_t)sample->channels * (uint32_t)(sample->bits / 8);
    uint32_t frames = block ? sample->bytes / block : 0;
    uint32_t loop_start = ARG(1), loop_end = ARG(2);
    if (!frames || loop_start >= frames ||
        (loop_end && (loop_end <= loop_start || loop_end > frames)))
        RET(3, 0);

    sample->loop_start = loop_start;
    sample->loop_end = loop_end;
    RET(3, 1);
}
HLE(FSOUND_Sample_GetLength)
{
    int i = fmod_sample_index(ARG(0));
    if (i < 0) RET(1, 0);
    uint32_t b = (uint32_t)fmod_samples[i].channels * (uint32_t)(fmod_samples[i].bits / 8);
    RET(1, b ? fmod_samples[i].bytes / b : 0);
}
HLE(FSOUND_Sample_GetDefaults)
{
    int i = fmod_sample_index(ARG(0));
    if (i < 0) RET(5, 0);
    FmodSample *p = &fmod_samples[i];
    if (ARG(1)) g_wr32(ARG(1), p->def_freq);
    if (ARG(2)) g_wr32(ARG(2), p->def_vol);
    if (ARG(3)) g_wr32(ARG(3), p->def_pan);
    if (ARG(4)) g_wr32(ARG(4), p->def_pri);
    RET(5, 1);
}
HLE(FSOUND_Sample_GetMode)
{
    int i = fmod_sample_index(ARG(0));
    RET(1, i >= 0 ? fmod_samples[i].mode : 0);
}

HLE(FSOUND_PlaySound)
{
    int si = fmod_sample_index(ARG(1));
    if (si < 0) RET(2, 0xffffffffu);
    int ch = fmod_play_pcm((int32_t)ARG(0), ARG(1), &fmod_samples[si]);
    RET(2, ch < 0 ? 0xffffffffu : (uint32_t)ch);
}
HLE(FSOUND_StopSound)
{
    int32_t ch = (int32_t)ARG(0);
    rt_audio_lock();
    if (ch == -3) {
        for (int c = 0; c < fmod_channels_max; c++) if (fmod_channels[c]) fmod_channels[c]->playing = 0;
    } else if (ch >= 0 && ch < fmod_channels_max && fmod_channels[ch]) fmod_channels[ch]->playing = 0;
    rt_audio_unlock();
    RET(1, 1);
}
HLE(FSOUND_SetVolume)
{
    int ch = (int32_t)ARG(0);
    uint32_t v = ARG(1); if (v > 255) v = 255;
    rt_audio_lock();
    if (ch == -3) {
        for (int i = 0; i < fmod_channels_max; i++)
            if (fmod_channels[i]) fmod_channels[i]->vol = (float)v / 255.0f;
    } else if (ch >= 0 && ch < fmod_channels_max && fmod_channels[ch]) {
        fmod_channels[ch]->vol = (float)v / 255.0f;
    }
    rt_audio_unlock();
    RET(2, 1);
}
HLE(FSOUND_SetPaused)
{
    int ch = (int32_t)ARG(0), paused = ARG(1) != 0;
    rt_audio_lock();
    if (ch == -3) {
        for (int i = 0; i < fmod_channels_max; i++)
            if (fmod_channels[i]) fmod_channels[i]->paused = paused;
    } else if (ch >= 0 && ch < fmod_channels_max && fmod_channels[ch]) {
        fmod_channels[ch]->paused = paused;
    }
    rt_audio_unlock();
    RET(2, 1);
}
HLE(FSOUND_SetLoopMode)
{
    int ch = (int32_t)ARG(0), loop = (ARG(1) & 0x6u) != 0;
    rt_audio_lock();
    if (ch == -3) {
        for (int i = 0; i < fmod_channels_max; i++)
            if (fmod_channels[i]) fmod_channels[i]->loop = loop;
    } else if (ch >= 0 && ch < fmod_channels_max && fmod_channels[ch]) {
        fmod_channels[ch]->loop = loop;
    }
    rt_audio_unlock();
    RET(2, 1);
}
HLE(FSOUND_IsPlaying)
{
    int ch = (int32_t)ARG(0), yes = 0;
    if (ch >= 0 && ch < fmod_channels_max) {
        rt_audio_lock();
        if (fmod_channels[ch]) yes = fmod_channels[ch]->playing && !fmod_channels[ch]->finished;
        rt_audio_unlock();
    }
    RET(1, yes);
}


/* Tracker music is decoded by the same libopenmpt backend used by BASS. */
#define FMUSIC_HANDLES 128
#define FMUSIC_HANDLE_BASE 0x20000u

typedef struct {
    openmpt_module_ext *ext;
    openmpt_module *mod;
} FmodMusic;

static FmodMusic *fmod_music[FMUSIC_HANDLES];
static RtVoice *fmod_music_voice[FMUSIC_HANDLES];

static int fmod_music_decode(void *ud, int16_t *out, int frames)
{
    FmodMusic *m = (FmodMusic *)ud;
    int done = 0;
    /* Match the upstream BASS/libopenmpt decode granularity. Smaller reads
     * keep tracker decoding bounded within each mixer pass. */
    while (done < frames) {
        int n = frames - done < 64 ? frames - done : 64;
        int got = (int)openmpt_module_read_interleaved_stereo(
            m->mod, RT_AUDIO_RATE, (size_t)n, out + 2 * done);
        done += got;
        if (got < n) break;
    }
    return done;
}

static int fmod_music_rewind(void *ud)
{
    FmodMusic *m = (FmodMusic *)ud;
    openmpt_module_set_position_order_row(m->mod, 0, 0);
    return 1;
}

static void fmod_music_log(const char *message, void *user)
{
    (void)user;
    if (rt_verbose) rt_log("[fmod/openmpt] %s\n", message);
}

static void fmod_music_free(void *ud)
{
    FmodMusic *m = (FmodMusic *)ud;
    if (m->ext) openmpt_module_ext_destroy(m->ext);
    free(m);
}

static int fmod_music_index(uint32_t handle)
{
    if (handle < FMUSIC_HANDLE_BASE ||
        handle >= FMUSIC_HANDLE_BASE + FMUSIC_HANDLES) return -1;
    return (int)(handle - FMUSIC_HANDLE_BASE);
}

HLE(FSOUND_Close)
{
    RtVoice *voices[FMUSIC_HANDLES + FMOD_CHANNEL_COUNT];
    int n = 0;
    rt_audio_lock();
    for (int i = 0; i < FMOD_CHANNEL_COUNT; i++) {
        if (fmod_channels[i]) voices[n++] = fmod_channels[i];
        fmod_channels[i] = NULL;
        fmod_channel_sample[i] = 0;
    }
    for (int i = 0; i < FMUSIC_HANDLES; i++) {
        if (fmod_music_voice[i]) voices[n++] = fmod_music_voice[i];
        fmod_music_voice[i] = NULL;
        fmod_music[i] = NULL;
    }
    rt_audio_unlock();
    for (int i = 0; i < n; i++) rt_voice_free(voices[i]);
    rt_audio_lock();
    for (int i = 0; i < FMOD_SAMPLE_COUNT; i++) fmod_sample_clear(i);
    for (int i = 0; i < FMOD_STREAM_COUNT; i++) {
        fmod_vorbis_free(fmod_streams[i].vorbis);
        free(fmod_streams[i].pcm);
        memset(&fmod_streams[i], 0, sizeof fmod_streams[i]);
    }
    rt_audio_unlock();
    fmod_channels_max = 32;
    RET(0, 1);
}

HLE(FMUSIC_LoadSong)
{
    char name[1024], host[2048];
    rt_a2u(ARG(0), name, sizeof name);
    rt_host_path(name, host, sizeof host);

    FILE *file = fopen(host, "rb");
    if (!file) {
        rt_log("[fmod] FMUSIC_LoadSong: can't open %s\n", name);
        RET(1, 0);
    }
    if (fseek(file, 0, SEEK_END) != 0) {
        fclose(file);
        RET(1, 0);
    }
    long length = ftell(file);
    if (length <= 0 || length > (128L << 20) ||
        fseek(file, 0, SEEK_SET) != 0) {
        fclose(file);
        RET(1, 0);
    }
    uint8_t *data = malloc((size_t)length);
    if (!data) {
        fclose(file);
        RET(1, 0);
    }
    size_t got = fread(data, 1, (size_t)length, file);
    fclose(file);
    if (got != (size_t)length) {
        free(data);
        RET(1, 0);
    }

    int error = 0;
    const char *message = NULL;
    openmpt_module_ext *ext = openmpt_module_ext_create_from_memory(
        data, (size_t)length, fmod_music_log, NULL, NULL, NULL, &error, &message, NULL);
    free(data);
    if (message) {
        if (!ext) rt_log("[fmod] FMUSIC_LoadSong(%s): %s\n", name, message);
        openmpt_free_string(message);
    }
    if (!ext) RET(1, 0);

    FmodMusic *m = calloc(1, sizeof *m);
    if (!m) {
        openmpt_module_ext_destroy(ext);
        RET(1, 0);
    }
    m->ext = ext;
    m->mod = openmpt_module_ext_get_module(ext);
    if (!m->mod) {
        fmod_music_free(m);
        RET(1, 0);
    }
    openmpt_module_set_repeat_count(m->mod, 0);
    openmpt_module_set_render_param(m->mod,
                                    OPENMPT_MODULE_RENDER_INTERPOLATIONFILTER_LENGTH, 2);

    RtVoice *voice = rt_voice_new();
    if (!voice) {
        fmod_music_free(m);
        RET(1, 0);
    }

    int slot = -1;
    rt_audio_lock();
    for (int i = 0; i < FMUSIC_HANDLES; i++) {
        if (!fmod_music[i]) { slot = i; break; }
    }
    if (slot >= 0) {
        fmod_music[slot] = m;
        fmod_music_voice[slot] = voice;
        voice->decode = fmod_music_decode;
        voice->rewind = fmod_music_rewind;
        voice->free_ud = fmod_music_free;
        voice->ud = m;
        voice->vol = 1.0f;
    }
    rt_audio_unlock();

    if (slot < 0) {
        rt_voice_free(voice);
        fmod_music_free(m);
        RET(1, 0);
    }
    rt_log("[fmod] loaded tracker music %s (%ld bytes): %d channels, %d orders, %.0f BPM\n",
           name, length, (int)openmpt_module_get_num_channels(m->mod),
           (int)openmpt_module_get_num_orders(m->mod),
           openmpt_module_get_current_tempo2(m->mod));
    RET(1, FMUSIC_HANDLE_BASE + (uint32_t)slot);
}

HLE(FMUSIC_PlaySong)
{
    int i = fmod_music_index(ARG(0));
    int ok = 0;
    if (i >= 0) {
        rt_audio_lock();
        RtVoice *v = fmod_music_voice[i];
        if (fmod_music[i] && v) {
            fmod_music_rewind(fmod_music[i]);
            v->finished = 0;
            v->playing = 1;
            v->paused = 0;
            ok = 1;
        }
        rt_audio_unlock();
    }
    RET(1, ok);
}

HLE(FMUSIC_StopSong)
{
    int i = fmod_music_index(ARG(0));
    int ok = 0;
    if (i >= 0) {
        rt_audio_lock();
        RtVoice *v = fmod_music_voice[i];
        if (fmod_music[i] && v) { v->playing = 0; ok = 1; }
        rt_audio_unlock();
    }
    RET(1, ok);
}

HLE(FMUSIC_SetLooping)
{
    int i = fmod_music_index(ARG(0));
    int ok = 0;
    if (i >= 0) {
        rt_audio_lock();
        FmodMusic *m = fmod_music[i];
        if (m) { openmpt_module_set_repeat_count(m->mod, ARG(1) ? -1 : 0); ok = 1; }
        rt_audio_unlock();
    }
    RET(2, ok);
}

HLE(FMUSIC_SetOrder)
{
    int i = fmod_music_index(ARG(0));
    int ok = 0;
    if (i >= 0) {
        rt_audio_lock();
        FmodMusic *m = fmod_music[i];
        if (m) {
            openmpt_module_set_position_order_row(m->mod, (int32_t)ARG(1), 0);
            if (fmod_music_voice[i]) fmod_music_voice[i]->finished = 0;
            ok = 1;
        }
        rt_audio_unlock();
    }
    RET(2, ok);
}

HLE(FMUSIC_SetPaused)
{
    int i = fmod_music_index(ARG(0));
    int ok = 0;
    if (i >= 0) {
        rt_audio_lock();
        RtVoice *v = fmod_music_voice[i];
        if (fmod_music[i] && v) { v->paused = ARG(1) != 0; ok = 1; }
        rt_audio_unlock();
    }
    RET(2, ok);
}

HLE(FMUSIC_SetMasterVolume)
{
    int i = fmod_music_index(ARG(0));
    int ok = 0;
    if (i >= 0) {
        rt_audio_lock();
        RtVoice *v = fmod_music_voice[i];
        if (fmod_music[i] && v) {
            uint32_t volume = ARG(1);
            if (volume > 255) volume = 255;
            v->vol = (float)volume / 255.0f;
            ok = 1;
        }
        rt_audio_unlock();
    }
    RET(2, ok);
}

HLE(FMUSIC_IsPlaying)
{
    int i = fmod_music_index(ARG(0));
    int playing = 0;
    if (i >= 0) {
        rt_audio_lock();
        RtVoice *v = fmod_music_voice[i];
        if (fmod_music[i] && v)
            playing = v->playing && !v->paused && !v->finished;
        rt_audio_unlock();
    }
    RET(1, playing);
}


const HleEntry hle_fmod[] = {
    {"fmod.dll", "_FSOUND_SetBufferSize@4", FSOUND_SetBufferSize},
    {"fmod.dll", "_FSOUND_SetHWND@4", FSOUND_SetHWND},
    {"fmod.dll", "_FSOUND_Init@12", FSOUND_Init},
    {"fmod.dll", "_FSOUND_Close@0", FSOUND_Close},
    {"fmod.dll", "_FSOUND_Sample_Load@16", FSOUND_Sample_Load},
    {"fmod.dll", "_FSOUND_Sample_Alloc@28", FSOUND_Sample_Alloc},
    {"fmod.dll", "_FSOUND_Sample_Free@4", FSOUND_Sample_Free},
    {"fmod.dll", "_FSOUND_Sample_Lock@28", FSOUND_Sample_Lock},
    {"fmod.dll", "_FSOUND_Sample_Unlock@20", FSOUND_Sample_Unlock},
    {"fmod.dll", "_FSOUND_Sample_SetLoopPoints@12", FSOUND_Sample_SetLoopPoints},
    {"fmod.dll", "_FSOUND_Sample_GetLength@4", FSOUND_Sample_GetLength},
    {"fmod.dll", "_FSOUND_Sample_GetDefaults@20", FSOUND_Sample_GetDefaults},
    {"fmod.dll", "_FSOUND_Sample_GetMode@4", FSOUND_Sample_GetMode},
    {"fmod.dll", "_FSOUND_PlaySound@8", FSOUND_PlaySound},
    {"fmod.dll", "_FSOUND_StopSound@4", FSOUND_StopSound},
    {"fmod.dll", "_FSOUND_SetVolume@8", FSOUND_SetVolume},
    {"fmod.dll", "_FSOUND_SetPaused@8", FSOUND_SetPaused},
    {"fmod.dll", "_FSOUND_SetLoopMode@8", FSOUND_SetLoopMode},
    {"fmod.dll", "_FSOUND_IsPlaying@4", FSOUND_IsPlaying},
    {"fmod.dll", "_FSOUND_Stream_OpenFile@12", FSOUND_Stream_OpenFile},
    {"fmod.dll", "_FSOUND_Stream_Close@4", FSOUND_Stream_Close},
    {"fmod.dll", "_FSOUND_Stream_Play@8", FSOUND_Stream_Play},
    {"fmod.dll", "_FMUSIC_LoadSong@4", FMUSIC_LoadSong},
    {"fmod.dll", "_FMUSIC_PlaySong@4", FMUSIC_PlaySong},
    {"fmod.dll", "_FMUSIC_StopSong@4", FMUSIC_StopSong},
    {"fmod.dll", "_FMUSIC_SetLooping@8", FMUSIC_SetLooping},
    {"fmod.dll", "_FMUSIC_SetOrder@8", FMUSIC_SetOrder},
    {"fmod.dll", "_FMUSIC_SetPaused@8", FMUSIC_SetPaused},
    {"fmod.dll", "_FMUSIC_SetMasterVolume@8", FMUSIC_SetMasterVolume},
    {"fmod.dll", "_FMUSIC_IsPlaying@4", FMUSIC_IsPlaying},
    {NULL, NULL, NULL}
};
