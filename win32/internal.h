/* Shared between the files in this directory */
#pragma once

#define WIN32_SHIM_IMPLEMENTATION
#include "shim.h"
#include "termios.h"

/* Set errno from a Windows or Winsock error code; returns -1 */
int w_fail(DWORD error);

/* If another thread has started exit(), stop the calling thread for good so
 * that it cannot use the port or print while exit handlers run */
void w_check_exiting(void);
bool w_exiting(void);
void w_wait(HANDLE handle, DWORD ms);
extern HANDLE w_exit_event;

/* console.c */
ssize_t console_read(char *buffer, size_t count);
ssize_t console_write(int fd, const char *data, size_t length);
void console_collect(bool enable);
bool console_due(void);
int console_getattr(int fd, struct termios *tio);
int console_setattr(int fd, const struct termios *tio);

/* serial.c: only one port is open at a time */
bool serial_is_port_name(const char *path);
bool serial_exists(const char *path);
int serial_open(const char *path);
void serial_close(void);
void serial_interrupt(void);
bool serial_ready(void);
HANDLE serial_event(void);
ssize_t serial_read(void *buffer, size_t count);
ssize_t serial_write(const void *buffer, size_t count);

#define SERIAL_FD 1000
#define is_serial(fd) ((fd) == SERIAL_FD)
