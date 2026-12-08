/* hle_kernel32.c: kernel32.dll for the recompiled game.
 * Arguments are read from the guest stack (ARG(n)); every function here is
 * stdcall, so RET(n, value) pops n arguments. */
#include <ctype.h>
#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#ifndef _WIN32
#include <fnmatch.h>
#endif
#include <sched.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <sys/stat.h>
#include <sys/time.h>
#include <time.h>
#include <unistd.h>

#include "rt.h"

#define PROCESS_HEAP 0x00a00000u
#define PSEUDO_PROCESS 0xffffffffu
#define PSEUDO_THREAD 0xfffffffeu

void rt_set_last_error(uint32_t e)
{
    RtThread *t = rt_thread_self();
    if (t) {
        t->last_error = e;
        g_wr32(t->teb + 0x34, e);
    }
}
static uint32_t last_error(void)
{
    RtThread *t = rt_thread_self();
    return t ? g_rd32(t->teb + 0x34) : 0;
}

/* ---------------- modules ---------------- */
static const char *known_dlls[] = {"kernel32.dll", "user32.dll", "gdi32.dll", "advapi32.dll", "shell32.dll",
                                   "ole32.dll", "oleaut32.dll", "winmm.dll", "ws2_32.dll", "winhttp.dll",
                                   "ntdll.dll", "shfolder.dll", "version.dll", "ddraw.dll", "dsound.dll",
                                   "bass.dll", "kernelbase.dll", "imagehlp.dll", "fmod.dll", NULL};
#define MODULE_HANDLE(i) (0x70000000u + (uint32_t)(i) * 0x10000u)

