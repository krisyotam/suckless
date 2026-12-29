/* See LICENSE. GLib contracts for Surf's unpacked extension registry. */
#pragma clang safe_c types

typedef struct _GKeyFile GKeyFile;
typedef struct _GString GString;
typedef struct _GError GError;

char *__null_terminated _Owned (g_strdup)(const char *s);
const char *_Static g_get_user_config_dir(void);
char *__null_terminated _Owned g_path_get_basename(const char *path);

GString *_Owned g_string_new(const char *s);
GString *(g_string_append)(GString *s, const char *value);
char *__null_terminated _Owned g_string_free_and_steal(GString *_Owned s);

char *__null_terminated _Owned _Nullable g_key_file_get_string(GKeyFile *cfg,
    const char *group, const char *key, GError *_Unchecked _Nullable *_Nullable err);
char *__null_terminated _Owned g_strndup(const char *s, size_t n);
char *__null_terminated g_strchug(char *__null_terminated s);
char *__null_terminated g_strchomp(char *__null_terminated s);

#include <glib.h>
int g_mkdir_with_parents(const char *path, int mode);
int g_file_test(const char *path, GFileTest test);
void g_key_file_free(GKeyFile *_Owned cfg);
GKeyFile *_Owned g_key_file_new(void)
    __attribute__((malloc(g_key_file_free, 1)));
int g_key_file_load_from_file(GKeyFile *cfg, const char *file,
    GKeyFileFlags flags, GError *_Unchecked _Nullable *_Nullable err);
int g_key_file_save_to_file(GKeyFile *cfg, const char *file,
    GError *_Unchecked _Nullable *_Nullable err);
int g_key_file_has_group(GKeyFile *cfg, const char *name);
int g_key_file_remove_group(GKeyFile *cfg, const char *name,
    GError *_Unchecked _Nullable *_Nullable err);
int g_key_file_get_boolean(GKeyFile *cfg, const char *group, const char *key,
    GError *_Unchecked _Nullable *_Nullable err);
void g_key_file_set_string(GKeyFile *cfg, const char *group,
    const char *key, const char *value);
void g_key_file_set_boolean(GKeyFile *cfg, const char *group,
    const char *key, int value);

int g_utf8_validate(const char *s, gssize maxlen, const char *_Unchecked *_Nullable end);
