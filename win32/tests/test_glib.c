/* Prints how a key file is parsed. run_host_tests.sh builds this with both the
 * real glib and glib_mini.c and compares the output. */
#include <glib.h>
#include <stdio.h>
#include <string.h>

static void show(const char *what, const char *value, GError **error)
{
    // Wording differs from glib, so compare only the kind of error
    printf("  %s: %s %d\n", what, value ? value : "(null)", *error ? (*error)->code : -1);
    if (*error)
    {
        g_error_free(*error);
        *error = NULL;
    }
}

static gint compare(gconstpointer a, gconstpointer b)
{
    return strcmp(a, b) / 1 > 0 ? 1 : strcmp(a, b) < 0 ? -1 : 0;
}

int main(int argc, char *argv[])
{
    static const char *keys[] = { "a", "b", "c", "key with space", "device", "pattern", "n", "flag", "missing" };
    GError *error = NULL;
    GKeyFile *file = g_key_file_new();
    char number[32];

    (void) argc;
    printf("load %d\n", g_key_file_load_from_file(file, argv[1], G_KEY_FILE_NONE, &error));
    show("load", "", &error);

    gsize count;
    char **groups = g_key_file_get_groups(file, &count);
    printf("groups %d\n", (int) count);
    for (gsize i = 0; i < count; i++)
    {
        printf("[%s] %d\n", groups[i], g_key_file_has_group(file, groups[i]));
        for (gsize k = 0; k < sizeof(keys) / sizeof(*keys); k++)
        {
            char *value = g_key_file_get_string(file, groups[i], keys[k], &error);
            if (error && error->code == G_KEY_FILE_ERROR_INVALID_VALUE)
            {
                g_free(value);
                value = NULL; // glib returns the text as well; tio stops at the error
            }
            show(keys[k], value, &error);
            g_free(value);
            sprintf(number, "%d", g_key_file_get_integer(file, groups[i], keys[k], &error));
            show("int", number, &error);
            sprintf(number, "%d", g_key_file_get_boolean(file, groups[i], keys[k], &error));
            show("bool", number, &error);
        }
    }
    g_strfreev(groups);
    g_key_file_get_string(file, "no such group", "a", &error);
    show("group", NULL, &error);
    g_key_file_free(file);

    GList *list = NULL;
    const char *words[] = { "pear", "apple", "fig", "apple", "kiwi" };
    for (int i = 0; i < 5; i++)
    {
        list = g_list_append(list, g_strdup(words[i]));
    }
    list = g_list_sort(list, compare);
    for (GList *i = list; i; i = g_list_next(i))
    {
        printf("%s ", (char *) i->data);
    }
    printf("%d %s %d\n", g_list_length(list), (char *) g_list_last(list)->data,
           g_list_find_custom(list, "fig", compare) != NULL);
    g_list_free_full(list, g_free);
    return 0;
}
