/* MIT. Page actions and qutebrowser userscripts. */
#include <gio/gio.h>
#include <string.h>

#include "actions.h"

#define SCRIPTS "/usr/share/qutebrowser/userscripts/"
#define READER "/usr/lib/node_modules/@mozilla/readability/Readability.js"

static const char *_Nullable after(const char *text, const char *prefix);
static int hashost(const char *url);
static int weburl(const char *url);
static void reply(Surf *ui, const char *line);
static void result(GObject *obj, GAsyncResult *res, void *data);
static void writepage(const char *html, void *data);
static void userscript(Surf *ui, const char *path, int add, const char *url,
    const char *title, int page, int hint);
static void play(Surf *ui, const char *url);
static void zotero(Surf *ui, const char *url, const char *title, int hint);
static void reader(Surf *ui);
static void style(Surf *ui, const char *name);

static const char *_Nullable
after(const char *text, const char *prefix)
{
	while (*prefix && *text && *text == *prefix) {
		text++;
		prefix++;
	}
	if (*prefix)
		return NULL;
	return text;
}

/* GLib owns the hostname until g_uri_unref. */
__unsafe static int
hashost(const char *url)
{
	GUri *uri;
	int valid;

	if (!(uri = g_uri_parse(url, G_URI_FLAGS_ENCODED, NULL)))
		return 0;
	valid = g_uri_get_host(uri) && *g_uri_get_host(uri) &&
	    !g_uri_get_userinfo(uri);
	g_uri_unref(uri);
	return valid;
}

static int
weburl(const char *url)
{
	return url && (after(url, "https://") || after(url, "http://")) &&
	    !strpbrk(url, " \r\n\t") && !strstr(url, ";;") && hashost(url);
}

/* Feed targets come from the page. Never run arbitrary script output. */
static void
reply(Surf *ui, const char *line)
{
	const char *__null_terminated arg;

	if ((arg = after(line, "open -t ")) && weburl(arg))
		command(ui, line);
	else if ((arg = after(line, "message-info ")) ||
	    (arg = after(line, "message-error ")))
		message(ui, arg);
}

__unsafe static void
result(GObject *obj, GAsyncResult *res, void *data)
{
	GSubprocess *proc;
	char **__null_terminated lines, **__null_terminated line;
	char *__single out = NULL;
	Surf *__single ui;

	g_free(data);
	proc = G_SUBPROCESS(obj);
	ui = g_object_get_data(obj, "surf");
	if (!g_subprocess_communicate_utf8_finish(proc, res, &out, NULL, NULL)
	    || !g_subprocess_get_successful(proc)) {
		message(ui, "Userscript failed");
	} else if (out) {
		lines = g_strsplit(out, "\n", -1);
		for (line = lines; *line; line++)
			reply(ui, *line);
		g_strfreev(lines);
	}
	g_free(out);
}

__unsafe static void
writepage(const char *html, void *data)
{
	char *__single input;

	input = g_strdup(html ? html : "");
	g_subprocess_communicate_utf8_async(data, input, NULL, result, input);
	g_object_unref(data);
}

/* Pipe the DOM to the script and read its reply without temporary files. */
__unsafe static void
userscript(Surf *ui, const char *path, int add, const char *url,
    const char *title, int page, int hint)
{
	GSubprocessLauncher *l;
	GSubprocess *proc;

	l = g_subprocess_launcher_new(G_SUBPROCESS_FLAGS_STDIN_PIPE |
	    G_SUBPROCESS_FLAGS_STDOUT_PIPE | G_SUBPROCESS_FLAGS_STDERR_SILENCE);
	g_subprocess_launcher_setenv(l, "QUTE_URL", url, TRUE);
	g_subprocess_launcher_setenv(l, "QUTE_TITLE", title, TRUE);
	g_subprocess_launcher_setenv(l, "QUTE_MODE", hint ? "hints" : "normal",
	    TRUE);
	g_subprocess_launcher_setenv(l, "QUTE_HTML", "/dev/stdin", TRUE);
	g_subprocess_launcher_setenv(l, "QUTE_FIFO", "/dev/stdout", TRUE);
	proc = g_subprocess_launcher_spawn(l, NULL, path,
	    add ? "add" : NULL, NULL);
	g_object_unref(l);
	if (!proc) {
		message(ui, "Cannot start userscript");
		return;
	}
	g_object_set_data_full(G_OBJECT(proc), "surf", g_rc_box_acquire(ui),
	    g_rc_box_release);
	if (page)
		source(ui, writepage, proc);
	else
		writepage("", proc);
}

__unsafe static void
play(Surf *ui, const char *url)
{
	GSubprocess *proc;

	proc = g_subprocess_new(G_SUBPROCESS_FLAGS_STDOUT_SILENCE |
	    G_SUBPROCESS_FLAGS_STDERR_SILENCE, NULL, "mpv",
	    "--force-window", "--quiet", "--keep-open=yes", "--ytdl",
	    "--", url, NULL);
	if (!proc) {
		message(ui, "Cannot start mpv");
	} else {
		script(ui, "document.querySelectorAll('video,audio')"
		    ".forEach(v=>v.pause())");
		g_object_unref(proc);
	}
}

__unsafe static void
zotero(Surf *ui, const char *url, const char *title, int hint)
{
	char *__single path;

	path = g_build_filename(g_get_user_config_dir(),
	    "qutebrowser/userscripts/qute-zotero", NULL);
	userscript(ui, path, 0, url, title, !hint, hint);
	g_free(path);
}

__unsafe static void
reader(Surf *ui)
{
	char *__single js, *__single lib;

	if (!g_file_get_contents(READER, &lib, NULL, NULL)) {
		message(ui, "Install @mozilla/readability to use reader mode");
		return;
	}
	js = g_strconcat("(()=>{const module={};\n", lib, "\n"
	    "const d=document,b=d.body;"
	    "if(b.surfOriginal){d.body=b.surfOriginal;return}"
	    "const a=new Readability(d.cloneNode(true),"
	    "{serializer:el=>el}).parse();if(!a)return;"
	    "const r=d.createElement('body'),h=d.createElement('h1');"
	    "h.textContent=a.title;r.append(h,a.content);"
	    "r.style.cssText='max-width:650px;margin:30px auto;"
	    "padding:0 10px;line-height:1.4';"
	    "r.querySelectorAll('img').forEach(i=>i.style.maxWidth='100%');"
	    "r.surfOriginal=b;d.body=r;scrollTo(0,0)})()", NULL);
	script(ui, js);
	g_free(js);
	g_free(lib);
}

__unsafe static void
style(Surf *ui, const char *name)
{
	char *__single css, *__single escaped, *__single path, *__single sheet;
	const char *__single root;

	if (samestyle(ui, name)) {
		setstyle(ui, "", "");
		return;
	}
	root = g_get_user_config_dir();
	path = g_strdup_printf("%s/qutebrowser/solarized-everything-css/"
	    "css/%s/%s-all-sites.css", root, name, name);
	if (!g_file_test(path, G_FILE_TEST_IS_REGULAR)) {
		g_free(path);
		path = g_strdup_printf("%s/surf/styles/%s-all-sites.css",
		    root, name);
	}
	if (!g_file_get_contents(path, &css, NULL, NULL)) {
		g_free(path);
		message(ui, "Missing Solarized Everything CSS stylesheet");
		return;
	}
	g_free(path);
	escaped = g_uri_escape_string(css, NULL, FALSE);
	g_free(css);
	sheet = g_strdup_printf("(()=>{const d=document,"
	    "s=new CSSStyleSheet();s.surfTheme=true;"
	    "s.replaceSync(decodeURIComponent('%s'));"
	    "d.adoptedStyleSheets=[...d.adoptedStyleSheets.filter("
	    "t=>!t.surfTheme),s]})()", escaped);
	g_free(escaped);
	setstyle(ui, name, sheet);
	g_free(sheet);
}

int
action(Surf *ui, const char *text, const char *url, const char *title)
{
	const char *__null_terminated arg;
	int hint;

	if (!url)
		url = "";
	if (!title)
		title = "";
	if (!strcmp(text, "mpv")) {
		if (weburl(url))
			play(ui, url);
		else
			message(ui, "mpv needs a web URL");
	} else if (!strcmp(text, "feeds")) {
		userscript(ui, SCRIPTS "openfeeds", 0, url, title, 1, 0);
	} else if (!strcmp(text, "pin") || !strcmp(text, "pin add")) {
		userscript(ui, pinprogram(), strcmp(text, "pin"), url,
		    title, 0, 0);
	} else if (!strcmp(text, "rss") || !strcmp(text, "rss add")) {
		if (strcmp(text, "rss") && !weburl(url))
			message(ui, "RSS needs a web URL");
		else
			userscript(ui, SCRIPTS "rss", strcmp(text, "rss"),
			    url, title, 0, 0);
	} else if (!strcmp(text, "zotero") || !strcmp(text, "zotero-link")) {
		hint = !!strcmp(text, "zotero");
		if (hint && !weburl(url))
			message(ui, "Zotero needs a web URL");
		else
			zotero(ui, url, title, hint);
	} else if (!strcmp(text, "readability")) {
		reader(ui);
	} else if (!strcmp(text, "json")) {
		script(ui, "(()=>{const p=document.querySelector('pre')"
		    "||document.body;try{const data=JSON.parse(p.textContent,"
		    "(k,v,c)=>typeof v==='number'?JSON.rawJSON(c.source):v);"
		    "p.textContent=JSON.stringify(data,null,2);"
		    "p.style.whiteSpace='pre-wrap'}catch{}})()");
	} else if ((arg = after(text, "style "))) {
		if (!strcmp(arg, "apprentice") || !strcmp(arg, "darculized") ||
		    !strcmp(arg, "gruvbox") || !strcmp(arg, "solarized-dark") ||
		    !strcmp(arg, "solarized-light"))
			style(ui, arg);
		else
			message(ui, "Unknown stylesheet");
	} else {
		return 0;
	}
	return 1;
}
