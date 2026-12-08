/* hle_fmod.c: HLE for the legacy FMOD 3.x API used by this game.
 *
 * FMUSIC tracker playback is implemented with the runtime's libopenmpt mixer
 * path. The remaining FSOUND sample/effect exports are compatibility stubs
 * until their call-site arguments and buffer semantics are verified.
 *
 * Export names include their exact x86 stdcall decoration: rt_hle_lookup()
 * compares function names case-sensitively.
 */
#include <stdio.h>
#include <stdlib.h>

#include "rt_audio.h"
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
FMOD_STUB(FSOUND_Init, 3, 1)
FMOD_STUB(FSOUND_Sample_Load, 4, 0)
FMOD_STUB(FSOUND_Sample_Alloc, 7, 0)
FMOD_STUB(FSOUND_Sample_Free, 1, 1)
FMOD_STUB(FSOUND_Sample_Lock, 7, 0)
FMOD_STUB(FSOUND_Sample_Unlock, 5, 1)
FMOD_STUB(FSOUND_Sample_SetLoopPoints, 3, 1)
FMOD_STUB(FSOUND_Sample_GetLength, 1, 0)
FMOD_STUB(FSOUND_Sample_GetDefaults, 5, 0)
FMOD_STUB(FSOUND_Sample_GetMode, 1, 0)
FMOD_STUB(FSOUND_PlaySound, 2, 0xffffffffu)
FMOD_STUB(FSOUND_StopSound, 1, 1)
FMOD_STUB(FSOUND_SetVolume, 2, 1)
FMOD_STUB(FSOUND_SetPaused, 2, 1)
FMOD_STUB(FSOUND_SetLoopMode, 2, 1)
FMOD_STUB(FSOUND_IsPlaying, 1, 0)
FMOD_STUB(FSOUND_Stream_OpenFile, 3, 0)
FMOD_STUB(FSOUND_Stream_Close, 1, 1)
FMOD_STUB(FSOUND_Stream_Play, 2, 0xffffffffu)


#undef FMOD_STUB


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
    return (int)openmpt_module_read_interleaved_stereo(m->mod, RT_AUDIO_RATE,
                                                       (size_t)frames, out);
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
    if (rt_verbose) rt_log("[fmod/openmpt] %s\\n", message);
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
    RtVoice *voices[FMUSIC_HANDLES];
    rt_audio_lock();
    for (int i = 0; i < FMUSIC_HANDLES; i++) {
        voices[i] = fmod_music_voice[i];
        fmod_music_voice[i] = NULL;
        fmod_music[i] = NULL;
    }
    rt_audio_unlock();
    for (int i = 0; i < FMUSIC_HANDLES; i++)
        if (voices[i]) rt_voice_free(voices[i]);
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
