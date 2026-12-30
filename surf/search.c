/* MIT. Search shortcuts, quickmarks and bookmarks. */
#include <stddef.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>

#include "types/search-glib.h"
#include "search.h"

typedef struct {
	const char *_Static name;
	const char *_Static prefix;
	const char *_Static suffix;
} Engine;

static char *__null_terminated _Owned join(const char *a, const char *b,
    const char *c);
static char *__null_terminated _Owned search(const char *text);
static char *__null_terminated _Owned fileurl(const char *s);
static char *__null_terminated _Owned route(const char *s);
static int validkey(const char *key);
static void addmark(GHashTable *marks, GQueue *_Nullable order,
    const char *__counted_by(k) key, size_t k,
    const char *__counted_by(v) value, size_t v);
static void parsemarks(GHashTable *marks, GQueue *_Nullable order,
    char *__counted_by(n) buf, size_t n, int quick);
static int readmarks(GHashTable *marks, GQueue *_Nullable order,
    const char *path, int quick);
static GHashTable *loadmarks(int quick, GQueue *_Nullable order);
static int save(const char *key, const char *_Nullable url, int quick);
static void list(int quick, const char *_Nullable filter,
    void (*emit)(void *, const char *, const char *), void *data);

#include "engines.h"

static char *__null_terminated _Owned
join(const char *a, const char *b, const char *c)
{
	GString *_Owned out;

	out = g_string_new(a);
	(g_string_append)(out, b);
	(g_string_append)(out, c);
	return g_string_free_and_steal(out);
}

void
enginelist(void (*emit)(void *, const char *, const char *), void *data)
{
	char *__null_terminated _Owned url;
	size_t i;

	for (i = 1; i < G_N_ELEMENTS(engines); i++) {
		url = join(engines[i].prefix, "{}", engines[i].suffix);
		emit(data, engines[i].name, url);
		free(url);
	}
}

static char *__null_terminated _Owned
search(const char *text)
{
	const Engine *e;
	const char *__null_terminated end;
	char *__null_terminated _Owned query, *__null_terminated _Owned url;
	size_t i, n;

	e = engines;
	n = strcspn(text, " \t");
	for (i = 0; i < G_N_ELEMENTS(engines); i++) {
		if (strlen(engines[i].name) == n &&
		    !strncmp(engines[i].name, text, n)) {
			e = &engines[i];
			while (*text && *text != ' ' && *text != '\t')
				text++;
			while (*text == ' ' || *text == '\t')
				text++;
			break;
		}
	}
	if (!*text) {
		if (!strcmp(e->name, "!eth"))
			return (g_strdup)("https://eth.limo/");
		end = e->prefix;
		if (!strncmp(end, "https://", 8)) {
			for (i = 0; i < 8; i++)
				end++;
		}
		end = strchr(end, '/');
		if (end)
			return g_strndup(e->prefix, end - e->prefix + 1);
		return (g_strdup)(e->prefix);
	}
	query = g_uri_escape_string(text, "/", FALSE);
	url = join(e->prefix, query, e->suffix);
	free(query);
	return url;
}

static char *__null_terminated _Owned
fileurl(const char *s)
{
	char *__null_terminated _Owned path;
	char *__null_terminated _Owned _Nullable url;

	if (*s == '~') {
		s++;
		path = join(g_get_home_dir(), s, "");
	} else {
		path = g_canonicalize_filename(s, NULL);
	}
	url = g_filename_to_uri(path, NULL, NULL);
	free(path);
	if (!url)
		return (g_strdup)("about:blank");
	return url;
}

static char *__null_terminated _Owned
route(const char *s)
{
	const char *__null_terminated p;
	int domain = 0, local;
	size_t n;

	n = strcspn(s, ":/?#");
	local = (n == 9 && !strncasecmp(s, "localhost", n)) ||
	    !strncmp(s, "127.", 4) || !strncmp(s, "[::1]", 5);
	if (!*s)
		return (g_strdup)("about:blank");
	if (*s == '/' || !strncmp(s, "./", 2) ||
	    !strncmp(s, "../", 3) || !strncmp(s, "~/", 2))
		return fileurl(s);
	p = s;
	while (*p && !strchr(":/?#", *p)) {
		if (*p == '.')
			domain = 1;
		p++;
	}
	if (!strpbrk(s, " \t") && (local || domain ||
	    (*s == '[' && strchr(s, ']'))))
		return join(local ? "http://" : "https://", s, "");
	if (!strncmp(p, "://", 3) || !strncmp(s, "about:", 6) ||
	    !strncmp(s, "file:", 5) || !strncmp(s, "data:", 5) ||
	    !strncmp(s, "blob:", 5) || !strncmp(s, "view-source:", 12))
		return (g_strdup)(s);
	return search(s);
}

char *__null_terminated _Owned
resolve(const char *_Nullable text)
{
	char *__null_terminated _Owned s, *__null_terminated _Owned url;

	s = (g_strdup)(text ? text : "");
	g_strstrip(s);
	url = route(s);
	free(s);
	return url;
}

static int
validkey(const char *key)
{
	const char *__null_terminated p;
	int space = 0;

	if (!*key || *key == ' ' || *key == '\t')
		return 0;
	for (p = key; *p; p++) {
		if (*p == '\r' || *p == '\n')
			return 0;
		space = *p == ' ' || *p == '\t';
	}
	return !space;
}

__unsafe static void
addmark(GHashTable *marks, GQueue *_Nullable order,
    const char *__counted_by(k) key, size_t k,
    const char *__counted_by(v) value, size_t v)
{
	if (!g_utf8_validate(key, -1, NULL) ||
	    !g_utf8_validate(value, -1, NULL))
		return;
	if (order && !g_hash_table_contains(marks, key))
		g_queue_push_tail(order, g_strdup(key));
	g_hash_table_replace(marks, g_strdup(key), g_strdup(value));
}

/* Quickmarks end with a URL. Bookmarks begin with one. */
static void
parsemarks(GHashTable *marks, GQueue *_Nullable order,
    char *__counted_by(n) buf, size_t n, int quick)
{
	size_t end, i, key, split, value;

	i = 0;
	while (i + 1 < n) {
		key = i;
		while (i + 1 < n && buf[i] && buf[i] != '\n')
			i++;
		end = i++;
		while (end > key && strchr(" \t\r", buf[end - 1]))
			end--;
		while (key < end && strchr(" \t", buf[key]))
			key++;
		if (key == end)
			continue;
		split = end;
		if (quick) {
			while (split > key && !strchr(" \t", buf[split - 1]))
				split--;
			if (split == key)
				continue;
			value = split;
			while (split > key && strchr(" \t", buf[split - 1]))
				split--;
		} else {
			split = key;
			while (split < end && !strchr(" \t", buf[split]))
				split++;
			value = split < end ? split + 1 : end;
		}
		buf[split] = '\0';
		buf[end] = '\0';
		addmark(marks, order, buf + key, split - key + 1, buf + value,
		    end - value + 1);
	}
}

__unsafe static int
readmarks(GHashTable *marks, GQueue *_Nullable order,
    const char *path, int quick)
{
	GError *__single err = NULL;
	char *__single buf;
	size_t len;
	int ok;

	if (!g_file_get_contents(path, &buf, &len, &err)) {
		ok = g_error_matches(err, G_FILE_ERROR,
		    G_FILE_ERROR_NOENT);
		g_clear_error(&err);
		return ok;
	}
	/* g_file_get_contents includes one trailing NUL. */
	parsemarks(marks, order, __unsafe_forge_bidi_indexable(char *, buf,
	    len + 1), len + 1, quick);
	g_free(buf);
	return 1;
}

__unsafe static GHashTable *
loadmarks(int quick, GQueue *_Nullable order)
{
	GHashTable *marks;
	const char *__single dir;
	char *__single path;

	dir = g_get_user_config_dir();
	marks = g_hash_table_new_full(g_str_hash, g_str_equal, g_free, g_free);
	path = g_build_filename(dir, "qutebrowser",
	    quick ? "quickmarks" : "bookmarks/urls", NULL);
	readmarks(marks, order, path, quick);
	g_free(path);
	path = g_build_filename(dir, "surf",
	    quick ? "quickmarks" : "bookmarks", NULL);
	readmarks(marks, order, path, quick);
	g_free(path);
	return marks;
}

__unsafe char *__null_terminated _Owned _Nullable
markget(const char *name)
{
	GHashTable *marks;
	char *__null_terminated _Nullable url;

	marks = loadmarks(1, NULL);
	url = g_strdup(g_hash_table_lookup(marks, name));
	g_hash_table_unref(marks);
	return url;
}

__unsafe static int
save(const char *key, const char *_Nullable url, int quick)
{
	GHashTable *marks;
	GString *buf;
	GList *keys, *p;
	char *__single dir, *__single path, *__single value;
	int ok = 0;

	dir = g_build_filename(g_get_user_config_dir(), "surf", NULL);
	path = g_build_filename(dir, quick ? "quickmarks" : "bookmarks", NULL);
	marks = g_hash_table_new_full(g_str_hash, g_str_equal, g_free, g_free);
	if (g_mkdir_with_parents(dir, 0700) < 0 ||
	    !readmarks(marks, NULL, path, quick))
		goto done;
	if (url)
		g_hash_table_replace(marks, g_strdup(key),
		    g_strdup(quick ? url : ""));
	else if (!g_hash_table_remove(marks, key))
		goto done;
	buf = g_string_new(NULL);
	keys = g_hash_table_get_keys(marks);
	keys = g_list_sort(keys, (GCompareFunc)g_strcmp0);
	for (p = keys; p; p = p->next) {
		value = g_hash_table_lookup(marks, p->data);
		g_string_append(buf, (const char *)p->data);
		if (*value) {
			g_string_append_c(buf, ' ');
			g_string_append(buf, value);
		}
		g_string_append_c(buf, '\n');
	}
	ok = g_file_set_contents_full(path, buf->str, buf->len,
	    G_FILE_SET_CONTENTS_CONSISTENT, 0600, NULL);
	g_list_free(keys);
	(g_string_free)(buf, TRUE);
done:
	g_hash_table_unref(marks);
	g_free(path);
	g_free(dir);
	return ok;
}

int
markset(const char *name, const char *_Nullable url)
{
	return validkey(name) && (!url || (*url && !strpbrk(url, " \t\r\n")))
	    && save(name, url, 1);
}

int
unbookmark(const char *url)
{
	return save(url, NULL, 0);
}

int
bookmark(const char *url)
{
	return *url && !strpbrk(url, " \t\r\n") && save(url, url, 0);
}

__unsafe static void
list(int quick, const char *_Nullable filter,
    void (*emit)(void *, const char *, const char *), void *data)
{
	GHashTable *marks;
	GList *p;
	GQueue order = G_QUEUE_INIT;
	const char *__single key, *__single value;

	marks = loadmarks(quick, &order);
	for (p = order.head; p; p = p->next) {
		key = p->data;
		value = g_hash_table_lookup(marks, key);
		if (filter && *filter && !g_str_match_string(filter, key, TRUE)
		    && !g_str_match_string(filter, value, TRUE))
			continue;
		emit(data, key, value);
	}
	g_queue_clear_full(&order, g_free);
	g_hash_table_unref(marks);
}

void
marklist(const char *_Nullable filter,
    void (*emit)(void *, const char *, const char *), void *data)
{
	list(1, filter, emit, data);
}

void
bookmarklist(const char *_Nullable filter,
    void (*emit)(void *, const char *, const char *), void *data)
{
	list(0, filter, emit, data);
}
