#pragma once

#define TIOCMGET   1
#define TIOCMSET   2
#define TIOCGWINSZ 3

#define TIOCM_DTR 0x002
#define TIOCM_RTS 0x004
#define TIOCM_CTS 0x020
#define TIOCM_CD  0x040
#define TIOCM_RI  0x080
#define TIOCM_DSR 0x100

struct winsize
{
    unsigned short ws_row;
    unsigned short ws_col;
};

int ioctl(int fd, int request, void *arg);
