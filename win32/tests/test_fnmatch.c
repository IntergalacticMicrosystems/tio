/* Compares fnmatch.c with the C library's fnmatch() on generated patterns */
#define _GNU_SOURCE
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <fnmatch.h>

int my_fnmatch(const char *pattern, const char *string, int flags);

int main(void)
{
    static const char *parts[] = { "a", "b", "*", "?", "[ab]", "[!a]", "[a-c]", "!(a)", "@(a|b)", "*(ab|a)", "+(b)", "?(a)", "!(a|b*)", "\\*",
                                   "[[:digit:]]", "[[:alpha:]x]", "@([1|2]|a)", "@([)]|b)", "[\\]a]", "[\\-b]" };
    static const char chars[] = "abc*1|)]-";
    int tests = 0, failures = 0;

    srand(1);
    for (int i = 0; i < 300000; i++)
    {
        char pattern[64] = "", string[8] = "";
        int length = rand() % 6, count = 1 + rand() % 4, at = 0;
        for (int j = 0; j < count; j++)
        {
            at += sprintf(pattern + at, "%s", parts[rand() % (sizeof(parts) / sizeof(*parts))]);
        }
        for (int j = 0; j < length; j++)
        {
            string[j] = chars[rand() % (sizeof(chars) - 1)];
        }
        // After a *, glibc and bash treat !(...) at the end of the string in
        // odd ways, and not the same way as each other
        char *star = strchr(pattern, '*');
        if (star && strstr(star, "!("))
        {
            continue;
        }
        tests++;
        if ((fnmatch(pattern, string, FNM_EXTMATCH) == 0) != (my_fnmatch(pattern, string, FNM_EXTMATCH) == 0) && failures++ >= 0)
        {
            printf("differs: %s %s\n", pattern, string);
        }
    }
    printf("fnmatch: %d tests, %d failures\n", tests, failures);
    return failures != 0;
}
