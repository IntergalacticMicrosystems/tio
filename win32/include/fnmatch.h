#pragma once

#define FNM_NOMATCH  1
#define FNM_EXTMATCH 32

int fnmatch(const char *pattern, const char *string, int flags);
