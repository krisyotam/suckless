/* See LICENSE. Exercise extension state in a disposable profile. */
#include <glib.h>
#include <string.h>
#include <unistd.h>

#include "extensions.h"

static void check(const char *cmd, const char *expected);

static void
check(const char *cmd, const char *expected)
{
	char *s;

	s = cmd ? extcmd(cmd) : extswitch();
	g_assert_cmpstr(s, ==, expected);
	g_free(s);
}

int
main(void)
{
	char *a, *b, *both, *cmd, *dir;
	const char *saved = "Extensions saved. Restart Surf to apply.";

	dir = g_dir_make_tmp("surf-ext-XXXXXX", NULL);
	g_assert_nonnull(dir);
	g_assert_true(g_setenv("XDG_CONFIG_HOME", dir, TRUE));
	g_assert_cmpstr(g_get_user_config_dir(), ==, dir);
	g_assert_cmpint(chdir(dir), ==, 0);
	check(NULL, NULL);
	check("list", "No extensions configured");
	check("enable test", "Unknown extension");
	a = g_build_filename(dir, "test", NULL);
	b = g_build_filename(dir, "two words", NULL);
	both = g_strjoin(",", a, b, NULL);
	g_assert_cmpint(g_mkdir_with_parents(a, 0700), ==, 0);
	g_assert_cmpint(g_mkdir_with_parents(b, 0700), ==, 0);
	g_assert_true(g_file_set_contents("test/manifest.json", "{}", -1, NULL));
	g_assert_true(g_file_set_contents("two words/manifest.json", "{}",
	    -1, NULL));
	cmd = g_strconcat("add ", both, NULL);
	check(cmd, "Need /path with manifest.json, no commas");
	g_free(cmd);
	cmd = g_strconcat("add ", a, NULL);
	check(cmd, saved);
	check(cmd, "Extension name already registered");
	g_free(cmd);
	cmd = g_strconcat("add ", b, NULL);
	check(cmd, saved);
	g_free(cmd);
	check(NULL, both);
	check("disable two words", saved);
	check(NULL, a);
	check("list", "+test  -two words");
	check("enable two words", saved);
	check("remove test", saved);
	check(NULL, b);
	g_assert_cmpint(unlink("test/manifest.json"), ==, 0);
	g_assert_cmpint(unlink("two words/manifest.json"), ==, 0);
	check(NULL, NULL);
	check("", "+two words (missing)");
	check("remove two words", saved);
	check(NULL, NULL);
	unlink("surf/extensions");
	rmdir("surf");
	rmdir(a);
	rmdir(b);
	g_assert_cmpint(chdir(".."), ==, 0);
	g_assert_cmpint(rmdir(dir), ==, 0);
	g_free(a);
	g_free(b);
	g_free(both);
	g_free(dir);
	return 0;
}
