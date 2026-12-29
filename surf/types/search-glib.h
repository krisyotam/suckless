/* MIT. Safe C contracts for GLib strings used by Surf. */
#pragma clang safe_c types

typedef struct _GString GString;
typedef struct _GError GError;

char *__null_terminated _Owned (g_strdup)(const char *s);
char *__null_terminated _Owned g_strndup(const char *s, size_t n);
char *__null_terminated g_strchug(char *__null_terminated s);
char *__null_terminated g_strchomp(char *__null_terminated s);
char *__null_terminated _Owned g_uri_escape_string(const char *s,
    const char *reserved, int utf8);
char *__null_terminated _Owned g_canonicalize_filename(const char *path,
    const char *_Nullable base);
char *__null_terminated _Owned _Nullable g_filename_to_uri(const char *path,
    const char *_Nullable host, GError *_Unchecked _Nullable *_Nullable err);
const char *_Static g_get_home_dir(void);
GString *_Owned g_string_new(const char *s);
GString *(g_string_append)(GString *s, const char *value);
char *__null_terminated _Owned g_string_free_and_steal(GString *_Owned s);

#include <glib.h>
