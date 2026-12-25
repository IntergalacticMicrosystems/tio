#pragma once

#define LOCK_EX 1
#define LOCK_NB 2
#define LOCK_UN 4

/* Windows opens serial ports exclusively, so there is nothing to lock */
#define flock(fd, operation) 0
