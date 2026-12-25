/*
 * Shell wildcard matching: * ? [...] and, as in GNU fnmatch() with
 * FNM_EXTMATCH, ?(a|b) *(a|b) +(a|b) @(a|b) !(a|b).
 */

#include <ctype.h>
#include <stdbool.h>
#include <string.h>
#include "fnmatch.h"

static bool match(const char *p, const char *p_end, const char *s, const char *s_end);

/* If p is at a class like [:digit:], returns its end and whether c is in it */
static const char *match_class(const char *p, const char *p_end, unsigned char c, bool *found)
{
    static const struct { const char *name; int (*test)(int); } classes[] =
    {
        { "alnum", isalnum }, { "alpha", isalpha }, { "cntrl", iscntrl }, { "digit", isdigit },
        { "graph", isgraph }, { "lower", islower }, { "print", isprint }, { "punct", ispunct },
        { "space", isspace }, { "upper", isupper }, { "xdigit", isxdigit },
    };

    for (size_t i = 0; i < sizeof(classes) / sizeof(*classes); i++)
    {
        size_t length = strlen(classes[i].name);
        if ((size_t) (p_end - p) >= length + 4 && strncmp(p, "[:", 2) == 0 &&
            strncmp(p + 2, classes[i].name, length) == 0 && strncmp(p + 2 + length, ":]", 2) == 0)
        {
            *found = *found || classes[i].test(c);
            return p + length + 4;
        }
    }
    return NULL;
}

/* Returns the end of a [...] set, or NULL if it is not a complete set */
static const char *match_set(const char *p, const char *p_end, unsigned char c, bool *matched)
{
    bool negate = false;
    bool found = false;
    const char *first;

    p++;
    if (p < p_end && (*p == '!' || *p == '^'))
    {
        negate = true;
        p++;
    }
    for (first = p; p < p_end && (*p != ']' || p == first); p++)
    {
        const char *class_end = match_class(p, p_end, c, &found);
        if (class_end)
        {
            p = class_end - 1;
            continue;
        }
        if (*p == '\\' && p + 1 < p_end)
        {
            p++;
        }
        unsigned char low = *p;
        unsigned char high = low;
        if (p + 2 < p_end && p[1] == '-' && p[2] != ']')
        {
            p += 2;
            if (*p == '\\' && p + 1 < p_end)
            {
                p++;
            }
            high = *p;
        }
        found = found || (c >= low && c <= high);
    }
    *matched = found != negate;
    return p < p_end ? p + 1 : NULL;
}

/* If p is at an escaped character or a set, returns its last character, else p */
static const char *skip_quoted(const char *p, const char *p_end)
{
    bool matched;
    const char *end;

    if (*p == '\\' && p + 1 < p_end)
    {
        return p + 1;
    }
    if (*p == '[' && (end = match_set(p, p_end, 0, &matched)) != NULL)
    {
        return end - 1;
    }
    return p;
}

/* Returns the ) that closes the group whose contents start at p, or NULL */
static const char *group_end(const char *p, const char *p_end)
{
    int depth = 1;

    for (; p < p_end; p++)
    {
        const char *quoted = skip_quoted(p, p_end);
        if (quoted != p)
        {
            p = quoted;
        }
        else if (*p == '(')
        {
            depth++;
        }
        else if (*p == ')' && --depth == 0)
        {
            return p;
        }
    }
    return NULL;
}

/* Does any of the alternatives a|b|c match all of s? */
static bool match_any(const char *p, const char *p_end, const char *s, const char *s_end)
{
    const char *start = p;
    int depth = 0;

    for (; p < p_end; p++)
    {
        const char *quoted = skip_quoted(p, p_end);
        if (quoted != p)
        {
            p = quoted;
        }
        else if (*p == '(')
        {
            depth++;
        }
        else if (*p == ')')
        {
            depth--;
        }
        else if (*p == '|' && depth == 0)
        {
            if (match(start, p, s, s_end))
            {
                return true;
            }
            start = p + 1;
        }
    }
    return match(start, p_end, s, s_end);
}

static bool match_group(const char *p, const char *close, const char *p_end, const char *s, const char *s_end)
{
    char type = *p;
    const char *list = p + 2;
    const char *rest = close + 1;

    if ((type == '?' || type == '*') && match(rest, p_end, s, s_end))
    {
        return true;
    }
    for (const char *split = s; split <= s_end; split++)
    {
        if (match_any(list, close, s, split) == (type == '!'))
        {
            continue;
        }
        if (match(rest, p_end, split, s_end))
        {
            return true;
        }
        // Repeat the group on what follows, if this used up some characters
        if ((type == '*' || type == '+') && split > s && match_group(p, close, p_end, split, s_end))
        {
            return true;
        }
    }
    return false;
}

static bool match(const char *p, const char *p_end, const char *s, const char *s_end)
{
    for (; p < p_end; p++, s++)
    {
        if (p + 1 < p_end && p[1] == '(' && strchr("?*+@!", *p))
        {
            const char *close = group_end(p + 2, p_end);
            if (close)
            {
                return match_group(p, close, p_end, s, s_end);
            }
        }
        if (*p == '*')
        {
            // Several are the same as one, but would take much longer
            while (p + 1 < p_end && p[1] == '*' && !(p + 2 < p_end && p[2] == '('))
            {
                p++;
            }
            for (; s <= s_end; s++)
            {
                if (match(p + 1, p_end, s, s_end))
                {
                    return true;
                }
            }
            return false;
        }
        if (s == s_end)
        {
            return false;
        }
        if (*p == '?')
        {
            continue;
        }
        if (*p == '[')
        {
            bool matched;
            const char *end = match_set(p, p_end, *s, &matched);
            if (end)
            {
                if (!matched)
                {
                    return false;
                }
                p = end - 1;
                continue;
            }
        }
        if (*p == '\\' && p + 1 < p_end)
        {
            p++;
        }
        if (*p != *s)
        {
            return false;
        }
    }
    return s == s_end;
}

int fnmatch(const char *pattern, const char *string, int flags)
{
    (void) flags;
    return match(pattern, pattern + strlen(pattern), string, string + strlen(string)) ? 0 : FNM_NOMATCH;
}
