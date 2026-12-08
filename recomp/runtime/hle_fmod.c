/* hle_fmod.c: bootstrap HLE for the legacy FMOD 3.x API.
 *
 * This first pass deliberately resolves the exports requested by this game's
 * fmod.dll loader, but does not pretend to decode or play FMOD audio yet.
 * Unsupported resource creation returns NULL/0 and playback queries report
 * inactive. Control/cleanup calls return success where that is safe.
 *
 * Export names include their exact x86 stdcall decoration: rt_hle_lookup()
 * compares function names case-sensitively.
 */
#include "rt.h"

/* Log the first call to each placeholder, rather than flooding the game log. */
#define FMOD_STUB(name, nargs, result) \
    HLE(name) { \
        static int logged; \
        if (!logged++) rt_log("[fmod] " #name " is a compatibility stub; audio may be silent\\n"); \
        RET(nargs, result); \
    }

FMOD_STUB(FSOUND_SetBufferSize, 1, 1)
FMOD_STUB(FSOUND_SetHWND, 1, 1)
FMOD_STUB(FSOUND_Init, 3, 1)
FMOD_STUB(FSOUND_Close, 0, 1)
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

FMOD_STUB(FMUSIC_LoadSong, 1, 0)
FMOD_STUB(FMUSIC_PlaySong, 1, 0)
FMOD_STUB(FMUSIC_StopSong, 1, 1)
FMOD_STUB(FMUSIC_SetLooping, 2, 1)
FMOD_STUB(FMUSIC_SetOrder, 2, 1)
FMOD_STUB(FMUSIC_SetPaused, 2, 1)
FMOD_STUB(FMUSIC_SetMasterVolume, 2, 1)
FMOD_STUB(FMUSIC_IsPlaying, 1, 0)

#undef FMOD_STUB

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
