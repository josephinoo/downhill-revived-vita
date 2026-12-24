/* What the OS files of the host (host_win32.c, host_posix.c) give the shared host files
   (host_sdl.c, port/hle/host.c) beyond host_api.h. Paths are UTF-8 on every host, as SDL's are. */
#ifndef PORT_HOST_OS_H
#define PORT_HOST_OS_H

#include <stdio.h>

/* A C library FILE for path, mode "r", "rb", "r+b", "w" or "w+b". A read shares writes and
   deletes on Windows as well, so a driver can replace a file (the autopad script) while the game
   reads it. */
FILE *host_os_fopen(const char *path, const char *mode);

/* The system for the log (host.c log_version): the OS with its version, and the CPU's name, as
   "Windows 11 24H2 (build 26200), AMD Ryzen 5 7600 6-Core Processor". */
void host_os_system(char *out, unsigned size);

/* 64-bit seek and position of a FILE: the C library's own names for them. */
#ifdef _WIN32
#define host_fseek _fseeki64
#define host_ftell _ftelli64
#elif defined(__vita__)  /* its off_t has 32 bits, and the disc image 2.4 GB (port/vita/host_vita.c) */
int host_fseek(FILE *f, long long offset, int whence);
long long host_ftell(FILE *f);
#else
#define host_fseek fseeko
#define host_ftell ftello
#endif

/* The frame waits' sleep (host_wait_wall): SDL_DelayNS, or on macOS one that its timer coalescing
   does not make late (host_posix.c). */
#ifdef __APPLE__
void host_os_sleep_ns(unsigned long long ns);
#else
#define host_os_sleep_ns SDL_DelayNS
#endif

#endif
