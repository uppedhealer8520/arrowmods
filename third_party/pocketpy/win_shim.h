// mingw's default msvcrt has no timespec_get; pocketpy's time_ns() wants it on Windows.
#include <time.h>
#include <windows.h>
#define TIME_UTC 1
#define timespec_get am_timespec_get
static int am_timespec_get(struct timespec *ts, int base) {
    FILETIME ft; ULARGE_INTEGER u; (void)base;
    GetSystemTimeAsFileTime(&ft); u.LowPart = ft.dwLowDateTime; u.HighPart = ft.dwHighDateTime;
    u.QuadPart -= 116444736000000000ULL;
    ts->tv_sec = (time_t)(u.QuadPart / 10000000ULL); ts->tv_nsec = (long)((u.QuadPart % 10000000ULL) * 100);
    return base;
}
