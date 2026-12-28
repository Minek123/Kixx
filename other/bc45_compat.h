/* Compatibility for the 32-bit Borland C++ 4.5 build. */
#ifndef KIXX_BC45_COMPAT_H
#define KIXX_BC45_COMPAT_H

#include <windows.h>
#include <mmsystem.h>
#include <ole2.h>
#include <limits.h>
#include <math.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

/* The game formats only small integer fields into this buffer. */
static int snprintf(char *out, size_t max, const char *fmt, ...)
{
    char buf[1024];
    va_list ap;
    int n;
    va_start(ap, fmt);
    n = vsprintf(buf, fmt, ap);
    va_end(ap);
    strncpy(out, buf, max - 1);
    out[max - 1] = 0;
    return n;
}

static size_t wcslen(const wchar_t *s) { size_t n = 0; while (s[n]) n++; return n; }
static wchar_t *wcscpy(wchar_t *d, const wchar_t *s)
{
    wchar_t *r = d;
    while ((*d++ = *s++) != 0) {}
    return r;
}
static wchar_t *wcsrchr(const wchar_t *s, wchar_t c)
{
    wchar_t *r = NULL;
    for (; *s; s++) if (*s == c) r = (wchar_t *)s;
    return r;
}

/* LARGE_INTEGER with a QuadPart */
struct bc_large { DWORD LowPart; LONG HighPart; double QuadPart; };
static BOOL bc_counter(bc_large *out, BOOL frequency)
{
    DWORD v[2] = {0, 0};
    BOOL ok = frequency ? QueryPerformanceFrequency((LARGE_INTEGER *)v)
                        : QueryPerformanceCounter((LARGE_INTEGER *)v);
    out->LowPart = v[0];
    out->HighPart = (LONG)v[1];
    out->QuadPart = out->HighPart * 4294967296.0 + out->LowPart;
    return ok;
}
static BOOL bc_QPC(bc_large *out) { return bc_counter(out, FALSE); }
static BOOL bc_QPF(bc_large *out) { return bc_counter(out, TRUE); }
#define LARGE_INTEGER bc_large
#define QueryPerformanceCounter bc_QPC
#define QueryPerformanceFrequency bc_QPF

/* the full Win32 JOYCAPSA; the one in BC 4.5 is shorter */
struct bc_joycaps {
    WORD wMid, wPid;
    char szPname[32];
    UINT wXmin, wXmax, wYmin, wYmax, wZmin, wZmax;
    UINT wNumButtons, wPeriodMin, wPeriodMax;
    UINT wRmin, wRmax, wUmin, wUmax, wVmin, wVmax, wCaps;
    UINT wMaxAxes, wNumAxes, wMaxButtons;
    char szRegKey[32], szOEMVxD[260];
};
static MMRESULT bc_joycaps_get(UINT id, bc_joycaps *caps, UINT size)
{
    return joyGetDevCaps(id, (JOYCAPS *)caps, size);
}
#define JOYCAPSA bc_joycaps
#define joyGetDevCapsA bc_joycaps_get

typedef struct {
    DWORD dwSize, dwFlags, dwXpos, dwYpos, dwZpos, dwRpos, dwUpos, dwVpos;
    DWORD dwButtons, dwButtonNumber, dwPOV, dwReserved1, dwReserved2;
} JOYINFOEX;
#define JOY_RETURNX 1
#define JOY_RETURNY 2
#define JOY_RETURNPOV 64
#define JOY_RETURNBUTTONS 128
#define JOYCAPS_HASPOV 16

/* Newer Win32 declarations provided by borland-win32.def. */
#ifndef CP_UTF8
#define CP_UTF8 65001
#endif
#ifndef DC_BRUSH
#define DC_BRUSH 18
#endif
#ifndef DC_PEN
#define DC_PEN 19
#endif
#ifndef SPI_GETWORKAREA
#define SPI_GETWORKAREA 48
#endif

extern "C" {
BOOL WINAPI SetProcessDPIAware(void);
COLORREF WINAPI SetDCBrushColor(HDC, COLORREF);
COLORREF WINAPI SetDCPenColor(HDC, COLORREF);
MMRESULT WINAPI joyGetPosEx(UINT, JOYINFOEX *);
}

/* The old header declares the same pointer as WAVEFORMAT instead of WAVEFORMATEX. */
#define waveOutOpen(dev, id, fmt, cb, user, flags) waveOutOpen(dev, id, (const WAVEFORMAT *)(fmt), cb, user, flags)

#include "wic-compat.h"

/* in C++ these take references, the C code passes pointers */
static HRESULT bc_create(const GUID *clsid, IUnknown *outer, DWORD ctx, const GUID *iid, void **out)
{
    return CoCreateInstance(*clsid, outer, ctx, *iid, out);
}
#define CoCreateInstance bc_create
#define COINIT_APARTMENTTHREADED 2
#define CoInitializeEx(p, flags) CoInitialize(p)

#endif
