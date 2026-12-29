/* See LICENSE. Unpacked Chromium extensions. */
#include <stddef.h>
#ifdef __SAFE_C__
#include "types/ext-glib.h"
#else
#include <glib.h>
#endif
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

#include "extensions.h"
#ifndef __SAFE_C__
#define __null_terminated
#define _Owned
#define _Nullable
#define __unsafe
#define __unsafe_indexable
#define _Static
#endif

static char *__null_terminated _Owned join(const char *dir, const char *suffix);
static int validpath(const char *_Nullable path);
static void append(GString *out, GKeyFile *cfg, int paths, const char *name);
__unsafe static void groups(GString *out, GKeyFile *cfg, int paths);
static char *__null_terminated _Owned extlist(GKeyFile *cfg, int paths);
static const char *_Static _Nullable edit(GKeyFile *cfg,
    const char *cmd, const char *arg);
static char *__null_terminated _Owned extensions(const char *cmd,
    const char *arg);

static char *__null_terminated _Owned
join(const char *dir, const char *suffix)
{
	GString *_Owned s;

	s = g_string_new(dir);
	(g_string_append)(s, suffix);
	return g_string_free_and_steal(s);
}

static int
validpath(const char *_Nullable path)
{
	char *__null_terminated _Owned file;
	int ok;

	/* Chromium splits load-extension on commas, without quoting. */
	if (!path || *path != '/' || strpbrk(path, ",\r\n\t") ||
	    !g_utf8_validate(path, -1, NULL))
		return 0;
	file = join(path, "/manifest.json");
	ok = g_file_test(file, G_FILE_TEST_IS_REGULAR) && !access(file, R_OK);
	free(file);
	return ok;
}

static void
append(GString *out, GKeyFile *cfg, int paths, const char *name)
{
	char *__null_terminated _Owned _Nullable path;
	int on, valid;

	path = g_key_file_get_string(cfg, name, "path", NULL);
	on = g_key_file_get_boolean(cfg, name, "enabled", NULL);
	valid = validpath(path);
	if (!paths) {
		if (out->len)
			(g_string_append)(out, "  ");
		if (on)
			(g_string_append)(out, "+");
		else
			(g_string_append)(out, "-");
		(g_string_append)(out, name);
		if (!valid)
			(g_string_append)(out, " (missing)");
	} else if (on && valid && path) {
		if (out->len)
			(g_string_append)(out, ",");
		(g_string_append)(out, path);
	}
	free(path);
}

/* GLib returns an owned vector ending in NULL. Its strings last until
 * g_strfreev. Safe C does not model ownership of char **. */
__unsafe static void
groups(GString *out, GKeyFile *cfg, int paths)
{
	char **__unsafe_indexable names;
	gsize i, n;

	names = g_key_file_get_groups(cfg, &n);
	for (i = 0; i < n; i++)
		append(out, cfg, paths, names[i]);
	g_strfreev(names);
}

static char *__null_terminated _Owned
extlist(GKeyFile *cfg, int paths)
{
	GString *_Owned out;

	out = g_string_new("");
	groups(out, cfg, paths);
	if (!paths && !out->len)
		(g_string_append)(out, "No extensions configured");
	return g_string_free_and_steal(out);
}

static const char *_Static _Nullable
edit(GKeyFile *cfg, const char *cmd, const char *arg)
{
	char *__null_terminated _Owned name;
	char *__null_terminated _Owned _Nullable path;
	const char *__null_terminated _Static _Nullable err = NULL;
	int on, valid;

	if (!strcmp(cmd, "add")) {
		if (!validpath(arg))
			return "Need /path with manifest.json, no commas";
		name = g_path_get_basename(arg);
		if (strpbrk(name, "[]") || !strcmp(name, ".") ||
		    !strcmp(name, "..") || *name == ' ')
			err = "Invalid extension directory name";
		else if (g_key_file_has_group(cfg, name))
			err = "Extension name already registered";
		else {
			g_key_file_set_string(cfg, name, "path", arg);
			g_key_file_set_boolean(cfg, name, "enabled", TRUE);
		}
		free(name);
		return err;
	}
	if (!g_key_file_has_group(cfg, arg))
		return "Unknown extension";
	if (!strcmp(cmd, "remove")) {
		g_key_file_remove_group(cfg, arg, NULL);
		return NULL;
	}
	on = !strcmp(cmd, "enable");
	path = g_key_file_get_string(cfg, arg, "path", NULL);
	valid = validpath(path);
	free(path);
	if (on && !valid)
		return "Missing manifest.json";
	g_key_file_set_boolean(cfg, arg, "enabled", on);
	return NULL;
}

static char *__null_terminated _Owned
extensions(const char *cmd, const char *arg)
{
	GKeyFile *_Owned cfg;
	char *__null_terminated _Owned dir, *__null_terminated _Owned file;
	char *__null_terminated _Owned msg;
	const char *__null_terminated _Nullable problem;

	dir = join(g_get_user_config_dir(), "/surf");
	file = join(dir, "/extensions");
	cfg = g_key_file_new();
	if (g_file_test(file, G_FILE_TEST_EXISTS) &&
	    !g_key_file_load_from_file(cfg, file, G_KEY_FILE_NONE, NULL)) {
		if (!*cmd)
			msg = (g_strdup)("");
		else
			msg = (g_strdup)("Cannot read Surf extensions file");
	} else if (!*arg) {
		msg = extlist(cfg, !*cmd);
	} else if ((problem = edit(cfg, cmd, arg))) {
		msg = (g_strdup)(problem);
	} else if (g_mkdir_with_parents(dir, 0700) < 0 ||
	    !g_key_file_save_to_file(cfg, file, NULL)) {
		msg = (g_strdup)("Cannot save Surf extensions file");
	} else {
		msg = (g_strdup)("Extensions saved. Restart Surf to apply.");
	}
	g_key_file_free(cfg);
	free(file);
	free(dir);
	return msg;
}

char *__null_terminated _Owned _Nullable
extswitch(void)
{
	char *__null_terminated _Owned paths;

	paths = extensions("", "");
	if (*paths)
		return paths;
	free(paths);
	return NULL;
}

char *__null_terminated _Owned
extcmd(const char *_Nullable args)
{
	char *__null_terminated _Nullable arg;
	char *__null_terminated _Owned cmd, *__null_terminated _Owned msg;
	char *__null_terminated _Owned text;

	if (!args)
		return extensions("list", "");
	text = (g_strdup)(args);
	g_strstrip(text);
	cmd = g_strndup(text, strcspn(text, " "));
	arg = strchr(text, ' ');
	if (arg)
		g_strstrip(arg);
	if (!arg && (!*cmd || !strcmp(cmd, "list")))
		msg = extensions("list", "");
	else if (arg && (!strcmp(cmd, "add") || !strcmp(cmd, "enable") ||
	    !strcmp(cmd, "disable") || !strcmp(cmd, "remove")))
		msg = extensions(cmd, arg);
	else
		msg = (g_strdup)(":ext list | add /path | "
		    "enable|disable|remove name");
	free(cmd);
	free(text);
	return msg;
}
