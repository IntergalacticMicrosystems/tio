/* POSIX regular expressions from the TRE library */
#pragma once

#include <tre.h>

#define regcomp  tre_regcomp
#define regexec  tre_regexec
#define regerror tre_regerror
#define regfree  tre_regfree
