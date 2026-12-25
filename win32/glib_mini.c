/*
 * The small part of glib that tio uses, for native Windows builds.
 *
 * glib itself is not used because its current releases require Windows 8.
 * tests/win32/test_glib.c compares this file with the real glib.
 */

#include <ctype.h>
#include <errno.h>
#include <limits.h>
#include <stdarg.h>
#include <stdio.h>
#include "glib.h"

struct entry
{
    char *key;
    char *value;
    struct entry *next;
};

struct group
{
    char *name;
    struct entry *entries;
    struct group *next;
};

struct _GKeyFile
{
    struct group *groups;
};

/* Memory and strings */

static void *check(void *mem)
{
    if (mem == NULL)
    {
        fputs("Out of memory\n", stderr);
        abort();
    }
    return mem;
}

void *g_malloc0(gsize size)
{
    return check(calloc(1, size ? size : 1));
}

void g_free(gpointer mem)
{
    free(mem);
}

static char *copy(const char *str, size_t len)
{
    char *result = g_malloc0(len + 1);
    memcpy(result, str, len);
    return result;
}

char *g_strdup(const char *str)
{
    return str ? copy(str, strlen(str)) : NULL;
}

void g_strfreev(char **array)
{
    for (char **p = array; p && *p; p++)
    {
        free(*p);
    }
    free(array);
}

GString *g_string_new(const char *init)
{
    GString *string = g_new0(GString, 1);
    return g_string_append(string, init ? init : "");
}

GString *g_string_append(GString *string, const char *val)
{
    size_t len = strlen(val);

    if (string->len + len + 1 > string->allocated_len)
    {
        string->allocated_len = (string->len + len + 1) * 2;
        string->str = check(realloc(string->str, string->allocated_len));
    }
    memcpy(string->str + string->len, val, len + 1);
    string->len += len;

    return string;
}

char *g_string_free(GString *string, gboolean free_segment)
{
    char *str = string->str;

    free(string);
    if (free_segment)
    {
        free(str);
        return NULL;
    }
    return str;
}

/* Errors */

static void set_error(GError **error, int code, const char *format, ...)
{
    char message[512];
    va_list args;

    if (error == NULL)
    {
        return;
    }
    va_start(args, format);
    vsnprintf(message, sizeof(message), format, args);
    va_end(args);

    *error = g_new0(GError, 1);
    (*error)->code = code;
    (*error)->message = g_strdup(message);
}

void g_error_free(GError *error)
{
    free(error->message);
    free(error);
}

/* Lists */

GList *g_list_last(GList *list)
{
    while (list && list->next)
    {
        list = list->next;
    }
    return list;
}

GList *g_list_append(GList *list, gpointer data)
{
    GList *item = g_new0(GList, 1);
    GList *last = g_list_last(list);

    item->data = data;
    item->prev = last;
    if (last == NULL)
    {
        return item;
    }
    last->next = item;
    return list;
}

guint g_list_length(GList *list)
{
    guint length = 0;

    for (; list; list = list->next)
    {
        length++;
    }
    return length;
}

GList *g_list_find_custom(GList *list, gconstpointer data, GCompareFunc compare)
{
    while (list && compare(list->data, data) != 0)
    {
        list = list->next;
    }
    return list;
}

/* Stable insertion sort: lists here hold a handful of serial ports */
GList *g_list_sort(GList *list, GCompareFunc compare)
{
    for (GList *i = list; i; i = i->next)
    {
        for (GList *j = i; j->prev && compare(j->prev->data, j->data) > 0; j = j->prev)
        {
            gpointer data = j->data;
            j->data = j->prev->data;
            j->prev->data = data;
        }
    }
    return list;
}

void g_list_free_full(GList *list, GDestroyNotify free_func)
{
    while (list)
    {
        GList *next = list->next;
        free_func(list->data);
        free(list);
        list = next;
    }
}

/* Key files */

GKeyFile *g_key_file_new(void)
{
    return g_new0(GKeyFile, 1);
}

void g_key_file_free(GKeyFile *key_file)
{
    struct group *group = key_file->groups;

    while (group)
    {
        struct group *next_group = group->next;
        struct entry *entry = group->entries;
        while (entry)
        {
            struct entry *next = entry->next;
            free(entry->key);
            free(entry->value);
            free(entry);
            entry = next;
        }
        free(group->name);
        free(group);
        group = next_group;
    }
    free(key_file);
}

static struct group *find_group(GKeyFile *key_file, const char *name)
{
    struct group *group = key_file->groups;

    while (group && strcmp(group->name, name) != 0)
    {
        group = group->next;
    }
    return group;
}

static struct group *add_group(GKeyFile *key_file, const char *name, size_t len)
{
    char *group_name = copy(name, len);
    struct group *group = find_group(key_file, group_name);

    if (group)
    {
        free(group_name);
        return group;
    }

    struct group **end = &key_file->groups;
    while (*end)
    {
        end = &(*end)->next;
    }
    *end = g_new0(struct group, 1);
    (*end)->name = group_name;
    return *end;
}

static void set_value(struct group *group, const char *key, size_t key_len, const char *value, size_t value_len)
{
    struct entry **end = &group->entries;

    while (*end && (strlen((*end)->key) != key_len || memcmp((*end)->key, key, key_len) != 0))
    {
        end = &(*end)->next;
    }
    if (*end == NULL)
    {
        *end = g_new0(struct entry, 1);
        (*end)->key = copy(key, key_len);
    }
    free((*end)->value);
    (*end)->value = copy(value, value_len);
}

static bool valid_group_name(const char *name, size_t len)
{
    for (size_t i = 0; i < len; i++)
    {
        if (name[i] == '[' || name[i] == ']' || iscntrl((unsigned char) name[i]))
        {
            return false;
        }
    }
    return len > 0;
}

/* A key is anything without brackets, optionally followed by a [locale] */
static bool valid_key_name(const char *key, size_t len)
{
    size_t i = 0;

    while (i < len && key[i] != '[' && key[i] != ']')
    {
        i++;
    }
    if (i == 0 || key[0] == ' ' || key[i - 1] == ' ')
    {
        return false;
    }
    if (i < len && key[i] == '[')
    {
        i++;
        while (i < len && (isalnum((unsigned char) key[i]) || (key[i] & 0x80) || strchr("-_.@", key[i])))
        {
            i++;
        }
        return i == len - 1 && key[i] == ']';
    }
    return i == len;
}

static bool parse_line(GKeyFile *key_file, struct group **group, const char *line, size_t len, GError **error)
{
    const char *end = line + len;

    while (line < end && isspace((unsigned char) *line))
    {
        line++;
    }

    // Blank or comment
    if (line == end || *line == '#')
    {
        return true;
    }

    // [group]
    if (*line == '[')
    {
        const char *close = memchr(line, ']', end - line);
        const char *rest = close ? close + 1 : end;
        while (rest < end && (*rest == ' ' || *rest == '\t'))
        {
            rest++;
        }
        if (close && rest == end)
        {
            if (!valid_group_name(line + 1, close - line - 1))
            {
                set_error(error, G_KEY_FILE_ERROR_PARSE, "Invalid group name: %.*s", (int) (close - line - 1), line + 1);
                return false;
            }
            *group = add_group(key_file, line + 1, close - line - 1);
            return true;
        }
    }

    // key=value
    const char *equal = memchr(line, '=', end - line);
    if (equal == NULL || equal == line)
    {
        set_error(error, G_KEY_FILE_ERROR_PARSE,
                  "Key file contains line \"%.*s\" which is not a key-value pair, group, or comment",
                  (int) (end - line), line);
        return false;
    }
    if (*group == NULL)
    {
        set_error(error, G_KEY_FILE_ERROR_GROUP_NOT_FOUND, "Key file does not start with a group");
        return false;
    }

    const char *key_end = equal;
    while (key_end > line && isspace((unsigned char) key_end[-1]))
    {
        key_end--;
    }
    if (!valid_key_name(line, key_end - line))
    {
        set_error(error, G_KEY_FILE_ERROR_PARSE, "Invalid key name: %.*s", (int) (key_end - line), line);
        return false;
    }

    const char *value = equal + 1;
    while (value < end && isspace((unsigned char) *value))
    {
        value++;
    }
    set_value(*group, line, key_end - line, value, end - value);
    return true;
}

gboolean g_key_file_load_from_data(GKeyFile *key_file, const char *data, gsize length, int flags, GError **error)
{
    struct group *group = NULL;
    const char *end = data + length;

    (void) flags;

    // Notepad may put a byte order mark at the start. glib rejects it.
    if (length >= 3 && memcmp(data, "\xef\xbb\xbf", 3) == 0)
    {
        data += 3;
    }

    while (data < end)
    {
        const char *newline = memchr(data, '\n', end - data);
        const char *line_end = newline ? newline : end;
        size_t len = line_end - data;

        if (newline && len > 0 && data[len - 1] == '\r')
        {
            len--;
        }
        if (!parse_line(key_file, &group, data, len, error))
        {
            return FALSE;
        }
        data = newline ? newline + 1 : end;
    }
    return TRUE;
}

gboolean g_key_file_load_from_file(GKeyFile *key_file, const char *file, int flags, GError **error)
{
    FILE *fp = fopen(file, "rb");
    if (fp == NULL)
    {
        set_error(error, G_KEY_FILE_ERROR_NOT_FOUND, "%s", strerror(errno));
        return FALSE;
    }

    GString *data = g_string_new(NULL);
    char buffer[4096];
    size_t count;
    while ((count = fread(buffer, 1, sizeof(buffer) - 1, fp)) > 0)
    {
        buffer[count] = '\0';
        g_string_append(data, buffer);
    }
    fclose(fp);

    gboolean result = g_key_file_load_from_data(key_file, data->str, data->len, flags, error);
    g_string_free(data, TRUE);
    return result;
}

gboolean g_key_file_has_group(GKeyFile *key_file, const char *group)
{
    return group && find_group(key_file, group) != NULL;
}

char **g_key_file_get_groups(GKeyFile *key_file, gsize *length)
{
    gsize count = 0;
    struct group *group;

    for (group = key_file->groups; group; group = group->next)
    {
        count++;
    }

    char **names = g_new0(char *, count + 1);
    count = 0;
    for (group = key_file->groups; group; group = group->next)
    {
        names[count++] = g_strdup(group->name);
    }
    if (length)
    {
        *length = count;
    }
    return names;
}

static const char *get_raw(GKeyFile *key_file, const char *group_name, const char *key, GError **error)
{
    struct group *group = find_group(key_file, group_name);
    if (group == NULL)
    {
        set_error(error, G_KEY_FILE_ERROR_GROUP_NOT_FOUND, "Key file does not have group \"%s\"", group_name);
        return NULL;
    }
    for (struct entry *entry = group->entries; entry; entry = entry->next)
    {
        if (strcmp(entry->key, key) == 0)
        {
            return entry->value;
        }
    }
    set_error(error, G_KEY_FILE_ERROR_KEY_NOT_FOUND, "Key file does not have key \"%s\" in group \"%s\"", key, group_name);
    return NULL;
}

char *g_key_file_get_string(GKeyFile *key_file, const char *group, const char *key, GError **error)
{
    const char *raw = get_raw(key_file, group, key, error);
    if (raw == NULL)
    {
        return NULL;
    }

    char *result = g_malloc0(strlen(raw) + 1);
    char *out = result;
    for (; *raw; raw++)
    {
        if (*raw != '\\')
        {
            *out++ = *raw;
            continue;
        }
        switch (*++raw)
        {
            case 's':  *out++ = ' ';  break;
            case 'n':  *out++ = '\n'; break;
            case 't':  *out++ = '\t'; break;
            case 'r':  *out++ = '\r'; break;
            case '\\': *out++ = '\\'; break;
            default:
                set_error(error, G_KEY_FILE_ERROR_INVALID_VALUE,
                          "Key \"%s\" in group \"%s\" has an invalid escape sequence (write \\\\ for a backslash)", key, group);
                free(result);
                return NULL;
        }
    }
    return result;
}

static void set_invalid(GError **error, const char *group, const char *key)
{
    set_error(error, G_KEY_FILE_ERROR_INVALID_VALUE,
              "Key file contains key \"%s\" in group \"%s\" which has a value that cannot be interpreted.", key, group);
}

/* Length without trailing whitespace */
static size_t trimmed_length(const char *str)
{
    size_t len = strlen(str);
    while (len > 0 && isspace((unsigned char) str[len - 1]))
    {
        len--;
    }
    return len;
}

int g_key_file_get_integer(GKeyFile *key_file, const char *group, const char *key, GError **error)
{
    const char *raw = get_raw(key_file, group, key, error);
    if (raw == NULL)
    {
        return 0;
    }

    char *end;
    errno = 0;
    long value = strtol(raw, &end, 10);
    if (end == raw || (*end && !isspace((unsigned char) *end)) || errno == ERANGE || value > INT_MAX || value < INT_MIN)
    {
        set_invalid(error, group, key);
        return 0;
    }
    return value;
}

gboolean g_key_file_get_boolean(GKeyFile *key_file, const char *group, const char *key, GError **error)
{
    const char *raw = get_raw(key_file, group, key, error);
    if (raw == NULL)
    {
        return FALSE;
    }

    size_t len = trimmed_length(raw);
    if ((len == 4 && memcmp(raw, "true", 4) == 0) || (len == 1 && *raw == '1'))
    {
        return TRUE;
    }
    if (!((len == 5 && memcmp(raw, "false", 5) == 0) || (len == 1 && *raw == '0')))
    {
        set_invalid(error, group, key);
    }
    return FALSE;
}
