/* The termios calls tio uses, implemented in win32/serial.c and win32/console.c */
#pragma once

typedef unsigned int tcflag_t;
typedef unsigned int speed_t;
typedef unsigned char cc_t;

struct termios
{
    tcflag_t c_iflag;
    tcflag_t c_oflag;
    tcflag_t c_cflag;
    tcflag_t c_lflag;
    cc_t c_cc[20];
    speed_t c_ispeed;
    speed_t c_ospeed;

    // Windows state captured by tcgetattr(), put back by tcsetattr()
    int w_saved;
    unsigned int w_mode;
    unsigned int w_dcb[8];
};

enum { VTIME, VMIN };

#define IXON   0x01
#define IXOFF  0x02
#define IXANY  0x04
#define INLCR  0x08
#define IGNCR  0x10
#define ICRNL  0x20

#define ISIG   0x01

#define CSIZE   0x003
#define CS5     0x000
#define CS6     0x001
#define CS7     0x002
#define CS8     0x003
#define CSTOPB  0x004
#define PARENB  0x008
#define PARODD  0x010
#define CMSPAR  0x020
#define CRTSCTS 0x040
#define CLOCAL  0x080
#define CREAD   0x100

#define TCSANOW   0
#define TCIOFLUSH 2

int tcgetattr(int fd, struct termios *tio);
int tcsetattr(int fd, int action, const struct termios *tio);
int tcflush(int fd, int queue);
int tcdrain(int fd);
int tcsendbreak(int fd, int duration);
int cfsetispeed(struct termios *tio, speed_t speed);
int cfsetospeed(struct termios *tio, speed_t speed);
void cfmakeraw(struct termios *tio);
