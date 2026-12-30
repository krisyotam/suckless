/* See LICENSE. Read local presentation data for a Chromium extension. */
#include <stddef.h>
#include <stdlib.h>
#include <string.h>

#include "types/ext-glib.h"
#include <json-glib/json-glib.h>

#include "addons.h"

static JsonObject *_Nullable object(JsonObject *_Nullable parent, const char *key);
static const char *_Nullable string(JsonObject *_Nullable parent, const char *key);
static const char *_Nullable iconfile(JsonObject *_Nullable icons);
static char *__null_terminated _Nullable resource(const char *dir,
    const char *_Nullable name);
static char *__null_terminated _Nullable page(const char *dir, const char *id,
    const char *_Nullable name);
static char *__null_terminated extensionid(const char *dir,
    const char *_Nullable key);

/* JSON nodes and strings are borrowed until the parser is released. */
__unsafe static JsonObject *_Nullable
object(JsonObject *_Nullable parent, const char *key)
{
	JsonNode *node;

	node = parent ? json_object_get_member(parent, key) : NULL;
	return node && JSON_NODE_HOLDS_OBJECT(node) ?
	    json_node_get_object(node) : NULL;
}

__unsafe static const char *_Nullable
string(JsonObject *_Nullable parent, const char *key)
{
	JsonNode *node;

	node = parent ? json_object_get_member(parent, key) : NULL;
	if (node && json_node_get_value_type(node) == G_TYPE_STRING)
		return json_node_get_string(node);
	return NULL;
}

__unsafe static const char *_Nullable
iconfile(JsonObject *_Nullable icons)
{
	JsonObjectIter iter;
	const char *__single key, *__null_terminated best = NULL;
	JsonNode *__single value;
	gint64 size, chosen = 0;

	if (!icons)
		return NULL;
	json_object_iter_init(&iter, icons);
	while (json_object_iter_next(&iter, &key, &value)) {
		if (json_node_get_value_type(value) != G_TYPE_STRING)
			continue;
		size = g_ascii_strtoll(key, NULL, 10);
		if (size > 0 && (!chosen || (chosen < 16 && size > chosen) ||
		    (size >= 16 && size < chosen))) {
			chosen = size;
			best = json_node_get_string(value);
		}
	}
	return best;
}

static int
inside(const char *dir, const char *path)
{
	while (*dir && *path && *dir == *path) {
		dir++;
		path++;
	}
	return !*dir && *path == '/';
}

/* Reject paths and symlinks that leave the extension directory. */
__unsafe static char *__null_terminated _Nullable
resource(const char *dir, const char *_Nullable name)
{
	char *__null_terminated path, *__null_terminated real;

	if (!name || !*name)
		return NULL;
	path = g_build_filename(dir, name, NULL);
	real = realpath(path, NULL);
	g_free(path);
	if (!real || !inside(dir, real) ||
	    !g_file_test(real, G_FILE_TEST_IS_REGULAR)) {
		free(real);
		return NULL;
	}
	return real;
}

__unsafe static char *__null_terminated _Nullable
page(const char *dir, const char *id, const char *_Nullable name)
{
	char *__null_terminated path, *__single escaped, *__null_terminated url;

	if (!(path = resource(dir, name)))
		return NULL;
	while (*name == '/')
		name++;
	escaped = g_uri_escape_string(name, "/", FALSE);
	url = g_strconcat("chrome-extension://", id, "/", escaped, NULL);
	g_free(escaped);
	free(path);
	return url;
}

/* The first 128 bits of Chromium's digest use the alphabet a through p. */
static void
encode(char *__counted_by(n) hex, size_t n)
{
	size_t i;

	if (n < 33)
		return;
	for (i = 0; i < 32; i++)
		hex[i] = 'a' + (hex[i] <= '9' ? hex[i] - '0' : hex[i] - 'a' + 10);
	hex[i] = '\0';
}

__unsafe static char *__null_terminated
extensionid(const char *dir, const char *_Nullable key)
{
	char *__null_terminated hex;
	guchar *__single bytes;
	size_t len;

	if (key) {
		bytes = g_base64_decode(key, &len);
		hex = g_compute_checksum_for_data(G_CHECKSUM_SHA256, bytes, len);
		g_free(bytes);
	} else {
		hex = g_compute_checksum_for_string(G_CHECKSUM_SHA256, dir, -1);
	}
	encode(__null_terminated_to_indexable(hex), strlen(hex));
	return hex;
}

__unsafe Addon *_Owned _Nullable
addonread(const char *path, const char *_Nullable installed)
{
	JsonParser *parser;
	JsonObject *manifest, *action;
	JsonNode *root;
	const char *__null_terminated name, *__null_terminated icon;
	const char *__null_terminated options;
	char *__null_terminated dir, *__null_terminated file, *__null_terminated id;
	Addon *a = NULL;

	if (!(dir = realpath(path, NULL)))
		return NULL;
	parser = json_parser_new();
	file = resource(dir, "manifest.json");
	if (!file || !json_parser_load_from_file(parser, file, NULL))
		goto done;
	root = json_parser_get_root(parser);
	if (!root || !JSON_NODE_HOLDS_OBJECT(root))
		goto done;
	manifest = json_node_get_object(root);
	action = object(manifest, "action");
	if (!action)
		action = object(manifest, "browser_action");
	icon = string(action, "default_icon");
	if (!icon)
		icon = iconfile(object(action, "default_icon"));
	if (!icon)
		icon = iconfile(object(manifest, "icons"));
	options = string(object(manifest, "options_ui"), "page");
	if (!options)
		options = string(manifest, "options_page");
	id = installed ? (g_strdup)(installed) :
	    extensionid(dir, string(manifest, "key"));
	a = g_new0(Addon, 1);
	name = string(manifest, "name");
	a->name = !name || !strncmp(name, "__MSG_", 6) ?
	    g_path_get_basename(path) : (g_strdup)(name);
	a->icon = resource(dir, icon);
	a->popup = page(dir, id, string(action, "default_popup"));
	a->options = page(dir, id, options);
	a->details = g_strconcat("chrome://extensions/?id=", id, NULL);
	g_free(id);
done:
	free(file);
	free(dir);
	g_object_unref(parser);
	return a;
}

__unsafe void
addonfree(void *_Owned data)
{
	Addon *__single a = data;

	g_free(a->name);
	free(a->icon);
	g_free(a->popup);
	g_free(a->options);
	g_free(a->details);
	g_free(a);
}
