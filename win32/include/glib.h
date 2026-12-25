/* The small part of glib that tio uses, for native Windows builds. */
#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdlib.h>
#include <string.h>

typedef char gchar;
typedef int gint;
typedef unsigned int guint;
typedef size_t gsize;
typedef int gboolean;
typedef void *gpointer;
typedef const void *gconstpointer;

#ifndef TRUE
#define TRUE 1
#define FALSE 0
#endif

typedef gint (*GCompareFunc)(gconstpointer a, gconstpointer b);
typedef void (*GDestroyNotify)(gpointer data);

typedef struct _GList
{
    gpointer data;
    struct _GList *next;
    struct _GList *prev;
} GList;

typedef struct
{
    char *str;
    gsize len;
    gsize allocated_len;
} GString;

typedef struct
{
    int code;
    char *message;
} GError;

typedef struct _GKeyFile GKeyFile;

/* Same values as glib's GKeyFileError */
enum
{
    G_KEY_FILE_ERROR_UNKNOWN_ENCODING,
    G_KEY_FILE_ERROR_PARSE,
    G_KEY_FILE_ERROR_NOT_FOUND,
    G_KEY_FILE_ERROR_KEY_NOT_FOUND,
    G_KEY_FILE_ERROR_GROUP_NOT_FOUND,
    G_KEY_FILE_ERROR_INVALID_VALUE
};

#define G_KEY_FILE_NONE 0

void *g_malloc0(gsize size);
#define g_new0(type, count) ((type *) g_malloc0(sizeof(type) * (count)))
void g_free(gpointer mem);
char *g_strdup(const char *str);
void g_strfreev(char **array);
void g_error_free(GError *error);

#define g_list_next(list) ((list) ? (list)->next : NULL)
GList *g_list_append(GList *list, gpointer data);
GList *g_list_last(GList *list);
GList *g_list_sort(GList *list, GCompareFunc compare);
GList *g_list_find_custom(GList *list, gconstpointer data, GCompareFunc compare);
guint g_list_length(GList *list);
void g_list_free_full(GList *list, GDestroyNotify free_func);

GString *g_string_new(const char *init);
GString *g_string_append(GString *string, const char *val);
char *g_string_free(GString *string, gboolean free_segment);

GKeyFile *g_key_file_new(void);
void g_key_file_free(GKeyFile *key_file);
gboolean g_key_file_load_from_data(GKeyFile *key_file, const char *data, gsize length, int flags, GError **error);
gboolean g_key_file_load_from_file(GKeyFile *key_file, const char *file, int flags, GError **error);
gboolean g_key_file_has_group(GKeyFile *key_file, const char *group);
char **g_key_file_get_groups(GKeyFile *key_file, gsize *length);
char *g_key_file_get_string(GKeyFile *key_file, const char *group, const char *key, GError **error);
int g_key_file_get_integer(GKeyFile *key_file, const char *group, const char *key, GError **error);
gboolean g_key_file_get_boolean(GKeyFile *key_file, const char *group, const char *key, GError **error);
