/* See LICENSE. Exercise extension state in a disposable profile. */
#include <glib.h>
#include <string.h>
#include <unistd.h>

#include "addons.h"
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

static void
metadata(const char *dir)
{
	static const char manifest[] =
	    "{\"manifest_version\":3,\"name\":\"Sample\",\"key\":\"YWJj\","
	    "\"action\":{\"default_icon\":{\"32\":\"other.png\","
	    "\"16\":\"/icon.png\"},\"default_popup\":\"menu file.html\"},"
	    "\"options_ui\":{\"page\":\"prefs.html\"}}";
	static const char invalid[] =
	    "{\"name\":\"__MSG_title__\",\"action\":{"
	    "\"default_icon\":\"../test/manifest.json\","
	    "\"default_popup\":\"link.html\"},\"options_page\":\"/missing\"}";
	static const char expected[] =
	    "chrome-extension://lkhibglpipabmpokebebeanofnkocccd/";
	Addon *a;
	char *path;

	g_assert_true(g_file_set_contents("two words/manifest.json", manifest,
	    -1, NULL));
	g_assert_true(g_file_set_contents("two words/icon.png", "", -1, NULL));
	g_assert_true(g_file_set_contents("two words/menu file.html", "",
	    -1, NULL));
	g_assert_true(g_file_set_contents("two words/prefs.html", "", -1, NULL));
	a = addonread(dir, NULL);
	g_assert_nonnull(a);
	g_assert_cmpstr(a->name, ==, "Sample");
	path = g_build_filename(dir, "icon.png", NULL);
	g_assert_cmpstr(a->icon, ==, path);
	g_free(path);
	path = g_strconcat(expected, "menu%20file.html", NULL);
	g_assert_cmpstr(a->popup, ==, path);
	g_free(path);
	path = g_strconcat(expected, "prefs.html", NULL);
	g_assert_cmpstr(a->options, ==, path);
	g_free(path);
	addonfree(a);

	/* A profile install keeps its ID across version directories. */
	a = addonread(dir, "abcdefghijklmnopabcdefghijklmnop");
	g_assert_nonnull(a);
	g_assert_cmpstr(a->popup, ==, "chrome-extension://"
	    "abcdefghijklmnopabcdefghijklmnop/menu%20file.html");
	g_assert_cmpstr(a->options, ==, "chrome-extension://"
	    "abcdefghijklmnopabcdefghijklmnop/prefs.html");
	g_assert_cmpstr(a->details, ==, "chrome://extensions/?id="
	    "abcdefghijklmnopabcdefghijklmnop");
	addonfree(a);

	g_assert_true(g_file_set_contents("two words/manifest.json", invalid,
	    -1, NULL));
	g_assert_cmpint(symlink("../test/manifest.json", "two words/link.html"),
	    ==, 0);
	a = addonread(dir, NULL);
	g_assert_nonnull(a);
	g_assert_cmpstr(a->name, ==, "two words");
	g_assert_null(a->icon);
	g_assert_null(a->popup);
	g_assert_null(a->options);
	g_assert_true(g_str_has_prefix(a->details, "chrome://extensions/?id="));
	addonfree(a);
	g_assert_true(g_file_set_contents("two words/manifest.json", "bad",
	    -1, NULL));
	g_assert_null(addonread(dir, NULL));
	unlink("two words/link.html");
	unlink("two words/icon.png");
	unlink("two words/menu file.html");
	unlink("two words/prefs.html");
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
	metadata(b);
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
