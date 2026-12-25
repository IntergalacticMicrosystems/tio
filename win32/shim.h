/*
 * Native Windows support.
 *
 * This header is included ahead of every tio source file in Windows builds
 * (see src/meson.build). It points the POSIX calls tio makes at the versions
 * in this directory, so that the tio sources themselves need few changes.
 *
 * Only functions available on Windows 7 may be used: check_imports.py fails
 * the build otherwise.
 */
#pragma once

#define _GNU_SOURCE

#define NOMINMAX
#include <winsock2.h>
#include <ws2tcpip.h>
#include <windows.h>

#include <errno.h>
#include <fcntl.h>
#include <io.h>
#include <libgen.h>
#include <limits.h>
#include <signal.h>
#include <stdarg.h>
#include <stdbool.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <sys/time.h>
#include <sys/types.h>
#include <time.h>
#include <unistd.h>
#include <sys/param.h>

/* winbase.h macros that clash with names in tty.h */
#undef PARITY_NONE
#undef PARITY_ODD
#undef PARITY_EVEN
#undef PARITY_MARK
#undef PARITY_SPACE

/* As on Linux. The C runtime's 512 and 260 would cut long input lines short. */
#undef BUFSIZ
#define BUFSIZ 8192
#undef PATH_MAX
#define PATH_MAX 4096

#define O_NOCTTY   0
#define O_NONBLOCK 0

#define S_ISLNK(mode)    0
#define lstat(path, st)  stat(path, st)

#define SIGHUP  SIGBREAK /* Console window closed */
#define SIGPIPE 0        /* Never raised on Windows */

#define MSG_NOSIGNAL 0

#ifndef timersub
#define timersub(a, b, result) \
    do \
    { \
        (result)->tv_sec = (a)->tv_sec - (b)->tv_sec; \
        (result)->tv_usec = (a)->tv_usec - (b)->tv_usec; \
        if ((result)->tv_usec < 0) \
        { \
            --(result)->tv_sec; \
            (result)->tv_usec += 1000000; \
        } \
    } while (0)
#endif

/* fd.c: descriptors for the serial port, pipe and sockets. Other descriptors
 * are passed on to the C runtime. */
int w_open(const char *path, int flags, ...);
int w_close(int fd);
ssize_t w_read(int fd, void *buffer, size_t count);
ssize_t w_write(int fd, const void *buffer, size_t count);
int w_access(const char *path, int mode);
int w_isatty(int fd);
int w_pipe(int fds[2]);
int w_select(int nfds, fd_set *read, fd_set *write, fd_set *except, struct timeval *timeout);
int w_poll(struct pollfd *fds, unsigned long count, int timeout);
int w_socket(int family, int type, int protocol);
int w_accept(int fd, struct sockaddr *addr, socklen_t *len);
int w_bind(int fd, const struct sockaddr *addr, socklen_t len);
int w_listen(int fd, int backlog);
int w_connect(int fd, const struct sockaddr *addr, socklen_t len);
int w_setsockopt(int fd, int level, int name, const void *value, socklen_t len);
ssize_t w_send(int fd, const void *buffer, size_t count, int flags);

/* console.c: output to the console or, if redirected, a file or pipe */
int w_printf(const char *format, ...) __attribute__((format(gnu_printf, 1, 2)));
int w_fprintf(FILE *stream, const char *format, ...) __attribute__((format(gnu_printf, 2, 3)));
int w_vprintf(const char *format, va_list args);
int w_putchar(int c);

/* compat.c */
void w_exit(int status) __attribute__((noreturn));
void w_sleep_us(unsigned long long us);
const char *w_strerror(int error);
char *w_program_dir(void);
int w_run_shell(int fd, const char *command, int *exit_status);
char *stpncpy(char *dst, const char *src, size_t n);

/* devices.c */
typedef struct
{
    char path[64];
    char id[512];       // Where the port is connected, for the topology ID
    char driver[64];
    char description[256];
    double uptime;
} w_device_t;

int w_list_devices(const w_device_t **devices);
bool w_arrival_known(void);     // False on Windows 7

#ifndef WIN32_SHIM_IMPLEMENTATION

#define open(...)                   w_open(__VA_ARGS__)
#define close(fd)                   w_close(fd)
#define read(fd, buf, n)            w_read(fd, buf, n)
#define write(fd, buf, n)           w_write(fd, buf, n)
#define access(path, mode)          w_access(path, mode)
#define isatty(fd)                  w_isatty(fd)
#define pipe(fds)                   w_pipe(fds)
#define fsync(fd)                   ((void) (fd), 0)
#define select(n, r, w, e, t)       w_select(n, r, w, e, t)
#define poll(fds, n, timeout)       w_poll(fds, n, timeout)
#define socket(f, t, p)             w_socket(f, t, p)
#define accept(fd, addr, len)       w_accept(fd, addr, len)
#define bind(fd, addr, len)         w_bind(fd, addr, len)
#define listen(fd, n)               w_listen(fd, n)
#define connect(fd, addr, len)      w_connect(fd, addr, len)
#define setsockopt(fd, l, n, v, s)  w_setsockopt(fd, l, n, v, s)
#define send(fd, buf, n, flags)     w_send(fd, buf, n, flags)

#define printf(...)                 w_printf(__VA_ARGS__)
#define fprintf(stream, ...)        w_fprintf(stream, __VA_ARGS__)
#define vprintf(format, args)       w_vprintf(format, args)
#undef putchar
#define putchar(c)                  w_putchar(c)

#define usleep(us)                  w_sleep_us(us)
#define sleep(s)                    w_sleep_us((s) * 1000000ULL)
#define strerror(error)             w_strerror(error)
#define exit(status)                w_exit(status)

#endif
