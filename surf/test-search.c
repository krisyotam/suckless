/* MIT. Exercise search and marks in a disposable configuration. */
#include <glib.h>
#include <string.h>
#include <unistd.h>

#include "search.h"

static void check(const char *query, const char *expected);
static void count(void *data, const char *name, const char *url);

static void
check(const char *query, const char *expected)
{
	char *url;

	url = resolve(query);
	g_assert_cmpstr(url, ==, expected);
	g_free(url);
}

static void
count(void *data, const char *name, const char *url)
{
	int *matches = data;

	g_assert_nonnull(name);
	g_assert_nonnull(url);
	(*matches)++;
}

static void
engine(void *data, const char *name, const char *pattern)
{
	GString *names = data;
	char *query, *url, *expected, **parts;

	g_assert_cmpstr(name, !=, "DEFAULT");
	if (names->len)
		g_assert_cmpstr(strrchr(names->str, ' ') + 1, <, name);
	g_string_append_c(names, ' ');
	g_string_append(names, name);
	parts = g_strsplit(pattern, "{}", -1);
	g_assert_cmpint(g_strv_length(parts), ==, 2);
	query = g_strconcat(name, " test", NULL);
	url = resolve(query);
	expected = g_strjoinv("test", parts);
	g_assert_cmpstr(url, ==, expected);
	g_free(expected);
	g_free(url);
	g_free(query);
	g_strfreev(parts);
}

static void
record(void *data, const char *first, const char *second)
{
	GString *s = data;

	g_string_append_printf(s, "%s %s\n", first, second);
}

int
main(void)
{
	char *dir, *url;
	GString *s;
	int matches = 0;
	const char *inherited = "\n  \t\r\ninvalid\n"
	    "two words https://qute.test/\r\n"
	    "letters\thttps://last.test/";

	dir = g_dir_make_tmp("surf-test-XXXXXX", NULL);
	g_assert_nonnull(dir);
	g_assert_true(g_setenv("XDG_CONFIG_HOME", dir, TRUE));
	g_assert_cmpstr(g_get_user_config_dir(), ==, dir);
	g_assert_cmpint(chdir(dir), ==, 0);
	s = g_string_new(NULL);
	enginelist(engine, s);
	g_assert_true(g_str_has_prefix(s->str, " !aa !arx !at !bzz "));
	g_string_free(s, TRUE);
	check(NULL, "about:blank");
	check("", "about:blank");
	check("  docs.test  ", "https://docs.test");
	check("localhost:9000", "http://localhost:9000");
	check("chrome://extensions", "chrome://extensions");
	check("file:///a", "file:///a");
	check("/a b", "file:///a%20b");
	check("a & b+", "https://kagi.com/search?q=a%20%26%20b%2B");
	check("site:a", "https://kagi.com/search?q=site%3Aa");
	check("gh", "https://github.com/");
	check("!eth", "https://eth.limo/");
	check("!pdf alpha", "https://kagi.com/search?q=alpha+filetype%3Apdf");
	check("[::1]:82", "http://[::1]:82");
	check("gh c#", "https://github.com/search?o=desc&q=c%23&s=stars");
	check("!eth foo", "https://foo.eth.limo/");
	check("!q Æ", "https://kagi.com/search?q=%22%C3%86%22");

	g_assert_cmpint(g_mkdir_with_parents("qutebrowser", 0700), ==, 0);
	g_assert_true(g_file_set_contents("qutebrowser/quickmarks",
	    inherited, -1, NULL));
	g_assert_null(markget("absent"));
	url = markget("letters");
	g_assert_cmpstr(url, ==, "https://last.test/");
	g_free(url);
	g_assert_true(markset("two words", "https://surf.test/"));
	g_assert_true(markset("next", "https://next.test/"));
	g_assert_false(markset("bad\nname", "https://surf.test/"));
	g_assert_false(markset("bad", "https://surf.test/\n"));
	url = markget("two words");
	g_assert_cmpstr(url, ==, "https://surf.test/");
	g_free(url);
	s = g_string_new(NULL);
	marklist(NULL, record, s);
	g_assert_cmpstr(s->str, ==, "two words https://surf.test/\n"
	    "letters https://last.test/\nnext https://next.test/\n");
	g_string_free(s, TRUE);
	marklist("two", count, &matches);
	g_assert_cmpint(matches, ==, 1);
	g_assert_null(markget("absent"));
	url = markget("letters");
	g_assert_cmpstr(url, ==, "https://last.test/");
	g_free(url);
	g_assert_true(markset("two words", NULL));
	g_assert_false(markset("two words", NULL));
	url = markget("two words");
	g_assert_cmpstr(url, ==, "https://qute.test/");
	g_free(url);
	g_assert_cmpint(g_mkdir_with_parents("qutebrowser/bookmarks", 0700),
	    ==, 0);
	g_assert_true(g_file_set_contents("qutebrowser/bookmarks/urls",
	    "https://other.test/ Title goes here", -1, NULL));
	g_assert_true(bookmark("https://surf.test/"));
	g_assert_true(bookmark("https://surf.test/"));
	matches = 0;
	bookmarklist(NULL, count, &matches);
	g_assert_cmpint(matches, ==, 2);
	matches = 0;
	bookmarklist("Title", count, &matches);
	g_assert_cmpint(matches, ==, 1);

	g_assert_true(unbookmark("https://surf.test/"));
	g_assert_false(unbookmark("https://other.test/"));
	s = g_string_new(NULL);
	bookmarklist(NULL, record, s);
	g_assert_cmpstr(s->str, ==, "https://other.test/ Title goes here\n");
	g_string_free(s, TRUE);
	unlink("qutebrowser/bookmarks/urls");
	rmdir("qutebrowser/bookmarks");
	unlink("qutebrowser/quickmarks");
	unlink("surf/quickmarks");
	unlink("surf/bookmarks");
	rmdir("qutebrowser");
	rmdir("surf");
	g_assert_cmpint(chdir(".."), ==, 0);
	g_assert_cmpint(rmdir(dir), ==, 0);
	g_free(dir);
	return 0;
}
