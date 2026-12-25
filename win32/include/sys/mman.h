#pragma once

#include <sys/types.h>

#define PROT_READ   1
#define MAP_PRIVATE 2

/* Reads the whole file into memory: tio only maps files it is about to send */
void *mmap(void *addr, size_t len, int prot, int flags, int fd, off_t offset);
int munmap(void *addr, size_t len);
