/* See LICENSE. Surf, a keyboard-driven CEF client for X11. */
#include <X11/XKBlib.h>
#include <X11/Xatom.h>
#include <err.h>
#include <gdk/gdkx.h>
#include <gtk/gtk.h>
#include <gtk/gtkx.h>
#include <math.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

#include <include/capi/cef_app_capi.h>
#include <include/capi/cef_browser_capi.h>
#include <include/capi/cef_client_capi.h>
#include <include/capi/cef_parser_capi.h>
#include <include/cef_api_hash.h>
#include <include/cef_version.h>

#include "actions.h"
#include "extensions.h"
#include "keys.h"
#include "search.h"

#define DROP(p) ((p)->base.release(&(p)->base))
#define BASE(t) { sizeof(t), retain, release, one, alive }
#define HANDLER(t, name) \
	static t name = { .base = BASE(t) }; \
	static t *get##name(cef_client_t *c) { \
		retain(&name.base); \
		return &name; \
	}

typedef struct {
	const char *key;
	const char *cmd;
} Key;

typedef struct {
	cef_browser_t *browser;
	cef_browser_host_t *host;
	GtkWidget *view;
	char *url;
	char *title;
	cef_registration_t *registration;
	int pending;
	int mode;
	int dark;
	int closing;
} Tab;

typedef struct {
	cef_string_visitor_t visitor;
	int refs;
	void (*callback)(const char *, void *);
	void *data;
} Source;

static void retain(cef_base_ref_counted_t *base);
static int release(cef_base_ref_counted_t *base);
static int one(cef_base_ref_counted_t *base);
static int alive(cef_base_ref_counted_t *base);
static void prompt(const char *text);
static void newtab(const char *url);
static void selecttab(Tab *tab);
static void refresh(void);
static void find(const char *text, int forward, int next);
static void closeall(void);
static void hint(const char *mode, int key);

static GtkWidget *win, *stack, *bar, *entry, *status, *tabs, *menu;
static GtkWidget *rows[7];
static char *choices[G_N_ELEMENTS(rows)], *lastfind, *lastclosed;
static int nchoices, selected, cycling, findforward, insert, hinting;
static int showstatus, showtabs, quitting, nojs, noimages;
static unsigned int timeout;
static Display *display;
static Window xid;
static Atom uri, go, searchprop;
static GList *pages;
static Tab *cur;
static char chord[8];
static char *scriptfile, *stylefile, *historyfile;
static int styles = 1, diskcache, inspector = 1, kiosk;
static double initialzoom;
static GHashTable *blocked;
static cef_dev_tools_message_observer_t observer = {
	.base = BASE(cef_dev_tools_message_observer_t)
};
static cef_app_t app = { .base = BASE(cef_app_t) };
static cef_client_t client = { .base = BASE(cef_client_t) };
static cef_browser_process_handler_t process = {
	.base = BASE(cef_browser_process_handler_t)
};
HANDLER(cef_keyboard_handler_t, keyboard)
HANDLER(cef_display_handler_t, screen)
HANDLER(cef_focus_handler_t, focushandler)
HANDLER(cef_life_span_handler_t, life)
HANDLER(cef_download_handler_t, downloads)
HANDLER(cef_request_handler_t, requests)
HANDLER(cef_load_handler_t, loads)

/* The app and its handlers have static storage. Visitors own a callback. */
static void
retain(cef_base_ref_counted_t *base)
{
}

static int
release(cef_base_ref_counted_t *base)
{
	return 0;
}

static void
addsource(cef_base_ref_counted_t *base)
{
	g_atomic_int_inc(&((Source *)base)->refs);
}

static int
dropsource(cef_base_ref_counted_t *base)
{
	Source *s;

	s = (Source *)base;
	if (!g_atomic_int_dec_and_test(&s->refs))
		return 0;
	if (s->callback)
		s->callback("", s->data);
	g_free(s);
	return 1;
}

static int
one(cef_base_ref_counted_t *base)
{
	return 0;
}

static int
alive(cef_base_ref_counted_t *base)
{
	return 1;
}

static cef_string_t
utf16(const char *text)
{
	cef_string_t s = { 0 };

	cef_string_utf8_to_utf16(text, strlen(text), &s);
	return s;
}

static char *
utf8(const cef_string_t *s)
{
	cef_string_utf8_t t = { 0 };
	char *result;

	if (!s || !s->length || !cef_string_utf16_to_utf8(s->str,
	    s->length, &t))
		return g_strdup("");
	result = g_strndup(t.str, t.length);
	cef_string_utf8_clear(&t);
	return result;
}

static void
received(cef_string_visitor_t *v, const cef_string_t *text)
{
	Source *s;
	char *html;

	s = (Source *)v;
	html = utf8(text);
	s->callback(html, s->data);
	s->callback = NULL;
	g_free(html);
}

void
source(void (*callback)(const char *, void *), void *data)
{
	cef_frame_t *frame;
	Source *s;

	frame = cur->browser->get_main_frame(cur->browser);
	if (!frame) {
		callback("", data);
		return;
	}
	s = g_new0(Source, 1);
	s->visitor.base = (cef_base_ref_counted_t)BASE(cef_string_visitor_t);
	s->visitor.base.add_ref = addsource;
	s->visitor.base.release = dropsource;
	s->visitor.visit = received;
	s->refs = 1;
	s->callback = callback;
	s->data = data;
	frame->get_source(frame, &s->visitor);

	DROP(frame);
}

void
script(const char *js)
{
	cef_string_t code;
	cef_frame_t *frame;

	if (!cur || !(frame = cur->browser->get_main_frame(cur->browser)))
		return;
	code = utf16(js);
	frame->execute_java_script(frame, &code, NULL, 1);
	cef_string_clear(&code);
	DROP(frame);
}

static void
load(const char *text, int tab)
{
	cef_string_t addr;
	cef_frame_t *frame;
	char *url;

	url = resolve(text);
	if (tab || !cur) {
		newtab(url);
	} else if ((frame = cur->browser->get_main_frame(cur->browser))) {
		addr = utf16(url);
		frame->load_url(frame, &addr);
		cef_string_clear(&addr);
		DROP(frame);
	}
	g_free(url);
}

static Tab *
lookup(cef_browser_t *browser)
{
	GList *p;
	Tab *t;

	for (p = pages; p; p = p->next) {
		t = p->data;
		if (browser->get_identifier(browser) ==
		    t->browser->get_identifier(t->browser))
			return t;
	}
	return NULL;
}

static void
refresh(void)
{
	GString *s;
	GList *p;
	Tab *t;
	char *title;

	if (!cur)
		return;
	title = g_strdup_printf("%s - surf", *cur->title ? cur->title : cur->url);
	gtk_window_set_title(GTK_WINDOW(win), title);
	g_free(title);
	XChangeProperty(display, xid, uri, XA_STRING, 8, PropModeReplace,
	    (unsigned char *)cur->url, strlen(cur->url));
	if (!timeout) {
		gtk_label_set_text(GTK_LABEL(status), insert ? "INSERT" : cur->url);
		gtk_widget_set_visible(status, (showstatus || insert) &&
		    !gtk_widget_get_visible(entry));
	}
	if (!showtabs)
		return;
	s = g_string_new(NULL);
	for (p = pages; p; p = p->next) {
		t = p->data;
		g_string_append_printf(s, "%s%s%s    ", t == cur ? "[" : "",
		    *t->title ? t->title : t->url, t == cur ? "]" : "");
	}
	gtk_label_set_text(GTK_LABEL(tabs), s->str);
	g_string_free(s, TRUE);
}

static gboolean
dismiss(void *data)
{
	timeout = 0;
	refresh();
	return G_SOURCE_REMOVE;
}

void
message(const char *text)
{
	if (timeout)
		g_source_remove(timeout);
	gtk_label_set_text(GTK_LABEL(status), text);
	gtk_widget_show(status);
	timeout = g_timeout_add(2700, dismiss, NULL);
}

static void
address(cef_display_handler_t *self, cef_browser_t *browser,
    cef_frame_t *frame, const cef_string_t *url)
{
	Tab *t;

	t = frame->is_main(frame) ? lookup(browser) : NULL;
	DROP(frame);
	DROP(browser);
	if (!t)
		return;
	g_free(t->url);
	t->url = utf8(url);
	if (t == cur) {
		insert = hinting = 0;
		chord[0] = 0;
	}
	refresh();
}

static void
titlechanged(cef_display_handler_t *self, cef_browser_t *browser,
    const cef_string_t *title)
{
	Tab *t;

	t = lookup(browser);
	DROP(browser);
	if (!t)
		return;
	g_free(t->title);
	t->title = utf8(title);
	refresh();
}

static void
resize(GtkWidget *view, GtkAllocation *rect, Tab *t)
{
	if (t->host && !t->closing)
		XResizeWindow(display, t->host->get_window_handle(t->host),
		    rect->width, rect->height);
}

static void
focus(void)
{
	if (!cur || cur->closing)
		return;
	gtk_widget_grab_focus(cur->view);
	cur->host->set_focus(cur->host, 1);
}

static void
selecttab(Tab *t)
{
	if (!t || t->closing)
		return;
	if (cur && !cur->closing)
		cur->host->set_focus(cur->host, 0);
	cur = t;
	insert = hinting = 0;
	gtk_stack_set_visible_child(GTK_STACK(stack), t->view);
	refresh();
	focus();
}

static void
newtab(const char *url)
{
	cef_browser_settings_t settings = { 0 };
	cef_window_info_t info = { 0 };
	cef_string_t addr;
	Tab *t;

	if (quitting)
		return;
	t = g_new0(Tab, 1);
	t->view = gtk_drawing_area_new();
	gtk_widget_set_visual(t->view, gtk_widget_get_visual(win));
	gtk_widget_set_can_focus(t->view, TRUE);
	gtk_container_add(GTK_CONTAINER(stack), t->view);
	gtk_widget_show(t->view);
	gtk_widget_realize(t->view);
	info.size = sizeof(info);
	info.runtime_style = CEF_RUNTIME_STYLE_ALLOY;
	info.parent_window = GDK_WINDOW_XID(gtk_widget_get_window(t->view));
	info.bounds.width = gtk_widget_get_allocated_width(stack);
	info.bounds.height = gtk_widget_get_allocated_height(stack);
	settings.size = sizeof(settings);
	settings.javascript = nojs ? STATE_DISABLED : STATE_DEFAULT;
	settings.image_loading = noimages ? STATE_DISABLED : STATE_DEFAULT;
	addr = utf16(url);
	XSync(display, False);
	t->browser = cef_browser_host_create_browser_sync(&info, &client,
	    &addr, &settings, NULL, NULL);
	cef_string_clear(&addr);
	if (!t->browser)
		errx(1, "cannot create CEF browser");
	t->host = t->browser->get_host(t->browser);
	if (initialzoom)
		t->host->set_zoom_level(t->host, initialzoom);
	XSync(cef_get_xdisplay(), False);
	t->url = g_strdup(url);
	t->title = g_strdup("");
	pages = g_list_append(pages, t);
	g_signal_connect(t->view, "size-allocate", G_CALLBACK(resize), t);
	selecttab(t);
}

static void
closetab(Tab *t)
{
	if (!t->closing) {
		t->closing = 1;
		t->host->close_browser(t->host, 1);
	}
}

static void
closed(cef_life_span_handler_t *self, cef_browser_t *browser)
{
	GList *p;
	Tab *t, *next;

	t = lookup(browser);
	DROP(browser);
	if (!t)
		return;
	p = g_list_find(pages, t);
	next = p->next ? p->next->data : p->prev ? p->prev->data : NULL;
	pages = g_list_delete_link(pages, p);
	if (cur == t) {
		cur = NULL;
		selecttab(next);
	}
	gtk_widget_destroy(t->view);
	if (t->registration)
		DROP(t->registration);
	DROP(t->host);
	DROP(t->browser);
	g_free(lastclosed);
	lastclosed = t->url;
	g_free(t->title);
	g_free(t);
	if (!pages)
		cef_quit_message_loop();
}

static void
cycle(int forward)
{
	GList *p;

	p = g_list_find(pages, cur);
	p = forward ? p->next : p->prev;
	if (!p)
		p = forward ? pages : g_list_last(pages);
	selecttab(p->data);
}

static void
find(const char *text, int forward, int next)
{
	cef_string_t term;

	if (!text || !*text) {
		cur->host->stop_finding(cur->host, 1);
		return;
	}
	if (!next) {
		g_free(lastfind);
		lastfind = g_strdup(text);
		findforward = forward;
	}
	term = utf16(text);
	cur->host->find(cur->host, &term, forward, 0, next);
	cef_string_clear(&term);
}

static int quick;
static char *prefix;

static void
offer(const char *name, const char *url)
{
	char *line;

	if (nchoices >= (int)G_N_ELEMENTS(rows))
		return;
	line = g_strdup_printf("%-20s   %s", name, url);
	gtk_label_set_text(GTK_LABEL(rows[nchoices]), line);
	gtk_widget_show(rows[nchoices]);
	g_free(line);
	choices[nchoices++] = g_strconcat(prefix, quick ? name : url, NULL);
}

/* Keep the DistroTube history format and limit menu reads to the tail. */
static void
history(const Tab *t)
{
	GDateTime *now;
	char *date, *title;
	FILE *fp;

	if (!(fp = fopen(historyfile, "a")))
		return;
	now = g_date_time_new_now_local();
	date = g_date_time_format(now, "%F %T");
	title = g_strdup(t->title);
	g_strdelimit(title, "\r\n\t", ' ');
	fprintf(fp, "%s %s %s\n", date, t->url, title);
	fclose(fp);
	g_free(date);
	g_free(title);
	g_date_time_unref(now);
}

static void
recent(const char *filter)
{
	FILE *fp;
	char *buf, **lines, *title, *url;
	size_t n;
	int i, j;

	if (nchoices == (int)G_N_ELEMENTS(rows) ||
	    !(fp = fopen(historyfile, "r")))
		return;
	if (fseek(fp, -65536L, SEEK_END) < 0)
		rewind(fp);
	buf = g_malloc(65537);
	n = fread(buf, 1, 65536, fp);
	fclose(fp);
	buf[n] = '\0';
	lines = g_strsplit(buf, "\n", -1);
	for (i = (int)g_strv_length(lines) - 1; i >= 0 &&
	    nchoices < (int)G_N_ELEMENTS(rows); i--) {
		if (strlen(lines[i]) < 21 || lines[i][19] != ' ' ||
		    !g_utf8_validate(lines[i], -1, NULL))
			continue;
		url = lines[i] + 20;
		if (!g_str_has_prefix(url, "https://") &&
		    !g_str_has_prefix(url, "http://"))
			continue;
		if (*filter && !g_str_match_string(filter, url, TRUE))
			continue;
		title = strchr(url, ' ');
		if (title)
			*title++ = '\0';
		for (j = 0; j < nchoices; j++)
			if (!strcmp(choices[j] + strlen(prefix), url))
				break;
		if (j == nchoices)
			offer(title && *title ? title : url, url);
	}
	g_strfreev(lines);
	g_free(buf);
}

static void
changed(GtkEntry *e, void *data)
{
	const char *s, *arg;
	int i;

	if (cycling)
		return;
	for (i = 0; i < nchoices; i++) {
		g_free(choices[i]);
		gtk_widget_hide(rows[i]);
		gtk_widget_set_name(rows[i], "row");
	}
	nchoices = 0;
	selected = -1;
	s = gtk_entry_get_text(e);
	quick = g_str_has_prefix(s, ":quickmark-load ") ||
	    g_str_has_prefix(s, ":quickmark-del ");
	if (quick || g_str_has_prefix(s, ":open ")) {
		arg = strchr(s, ' ') + 1;
		if (g_str_has_prefix(arg, "-t "))
			arg += 3;
		prefix = g_strndup(s, arg - s);
		marklist(arg, offer);
		if (!quick) {
			bookmarklist(arg, offer);
			recent(arg);
		}
		g_free(prefix);
	} else if ((*s == '/' || *s == '?') && cur) {
		find(s + 1, *s == '/', 0);
	}
	gtk_widget_set_visible(menu, nchoices > 0);
}

static int
setfocus(cef_focus_handler_t *self, cef_browser_t *browser,
    cef_focus_source_t reason)
{
	int deny;

	deny = gtk_widget_get_visible(entry) || (cur && lookup(browser) != cur);
	DROP(browser);
	return deny;
}

static gboolean
forwardkey(GtkWidget *widget, GdkEventKey *event, void *data)
{
	gtk_widget_event(entry, (GdkEvent *)event);
	return TRUE;
}

static gboolean
entryfocus(void *data)
{
	if (cur && gtk_widget_get_visible(entry)) {
		gtk_widget_grab_focus(entry);
		gdk_window_ensure_native(gtk_widget_get_window(bar));
		gtk_editable_set_position(GTK_EDITABLE(entry), -1);
		XSetInputFocus(display, GDK_WINDOW_XID(gtk_widget_get_window(bar)),
		    RevertToParent, CurrentTime);
		XFlush(display);
	}
	return G_SOURCE_REMOVE;
}

static void
prompt(const char *text)
{
	char *line;

	if (timeout) {
		g_source_remove(timeout);
		timeout = 0;
	}
	cur->host->set_focus(cur->host, 0);
	gtk_widget_hide(status);
	gtk_widget_show_all(bar);
	gtk_widget_grab_focus(entry);
	g_idle_add(entryfocus, NULL);
	line = !strcmp(text, ":open-current") ?
	    g_strconcat(":open ", cur->url, NULL) : g_strdup(text);
	gtk_entry_set_text(GTK_ENTRY(entry), line);
	gtk_editable_set_position(GTK_EDITABLE(entry), -1);
	g_free(line);
}

static gboolean
editkey(GtkWidget *widget, GdkEventKey *event, void *data)
{
	char *s;
	int dir, key, i;

	key = event->keyval;
	if (key == GDK_KEY_Tab || key == GDK_KEY_ISO_Left_Tab ||
	    key == GDK_KEY_Up || key == GDK_KEY_Down) {
		if (!nchoices)
			return TRUE;
		dir = key == GDK_KEY_Tab || key == GDK_KEY_Down ? 1 : -1;
		if (selected < 0 && dir < 0)
			selected = 0;
		selected = (selected + dir + nchoices) % nchoices;
		for (i = 0; i < nchoices; i++)
			gtk_widget_set_name(rows[i], i == selected ? "sel" : "row");
		cycling = 1;
		gtk_entry_set_text(GTK_ENTRY(entry), choices[selected]);
		gtk_editable_set_position(GTK_EDITABLE(entry), -1);
		cycling = 0;
		return TRUE;
	}
	if (key != GDK_KEY_Escape && key != GDK_KEY_Return &&
	    key != GDK_KEY_KP_Enter)
		return FALSE;
	s = g_strdup(gtk_entry_get_text(GTK_ENTRY(entry)));
	gtk_widget_hide(bar);
	gtk_widget_hide(entry);
	gtk_widget_hide(menu);
	focus();
	refresh();
	if (key == GDK_KEY_Escape) {
		if (*s == '/' || *s == '?')
			find(NULL, 0, 0);
	} else if (*s == ':') {
		command(s + 1);
	} else if (*s == '/' || *s == '?') {
		find(s + 1, *s == '/', 0);
	} else if (*s) {
		load(s, 0);
	}
	g_free(s);
	return TRUE;
}

static void
session(int save)
{
	GString *buf;
	GList *p;
	Tab *t;
	char *file, *data, **lines;
	int i;

	file = g_build_filename(g_get_user_config_dir(), "surf", "session", NULL);
	if (save) {
		buf = g_string_new(NULL);
		for (p = pages; p; p = p->next) {
			t = p->data;
			if (t != cur && !strpbrk(t->url, "\r\n"))
				g_string_append_printf(buf, "%s\n", t->url);
		}
		if (cur && !strpbrk(cur->url, "\r\n"))
			g_string_append_printf(buf, "%s\n", cur->url);
		if (!g_file_set_contents_full(file, buf->str, buf->len,
		    G_FILE_SET_CONTENTS_CONSISTENT, 0600, NULL))
			message("Cannot save session");
		g_string_free(buf, TRUE);
	} else if (g_file_get_contents(file, &data, NULL, NULL)) {
		lines = g_strsplit(data, "\n", -1);
		for (i = 0; lines[i]; i++)
			if (*lines[i])
				load(lines[i], 1);
		g_strfreev(lines);
		g_free(data);
	}
	g_free(file);
}

static void
closeall(void)
{
	GList *p;

	if (quitting)
		return;
	quitting = 1;
	session(1);
	for (p = pages; p; p = p->next)
		closetab(p->data);
}

static void
toggle(int js)
{
	cef_request_context_t *ctx;
	cef_string_t url;
	cef_content_setting_types_t type;
	int block;

	ctx = cur->host->get_request_context(cur->host);
	type = js ? CEF_CONTENT_SETTING_TYPE_JAVASCRIPT :
	    CEF_CONTENT_SETTING_TYPE_IMAGES;
	url = utf16(cur->url);
	block = ctx->get_content_setting(ctx, &url, &url, type) !=
	    CEF_CONTENT_SETTING_VALUE_BLOCK;
	ctx->set_content_setting(ctx, &url, &url, type, block ?
	    CEF_CONTENT_SETTING_VALUE_BLOCK : CEF_CONTENT_SETTING_VALUE_ALLOW);
	cef_string_clear(&url);
	DROP(&ctx->base);
	cur->browser->reload(cur->browser);
}

static void
darkmode(void)
{
	cef_dictionary_value_t *args;
	cef_string_t method, key;

	method = utf16("Emulation.setAutoDarkModeOverride");
	key = utf16("enabled");
	args = cef_dictionary_value_create();
	cur->dark = !cur->dark;
	args->set_bool(args, &key, cur->dark);
	cur->host->execute_dev_tools_method(cur->host, 0, &method, args);

	cef_string_clear(&method);
	cef_string_clear(&key);
}

static void
pasted(GtkClipboard *cb, const char *text, void *data)
{
	if (text && cur)
		load(text, 0);
}

void
command(const char *text)
{
	static const Key scroll[] = {
		{ "up", "scrollBy(0,-innerHeight/10)" },
		{ "down", "scrollBy(0,innerHeight/10)" },
		{ "left", "scrollBy(-innerWidth/10,0)" },
		{ "right", "scrollBy(innerWidth/10,0)" },
		{ "pageup", "scrollBy(0,-innerHeight/2)" },
		{ "pagedown", "scrollBy(0,innerHeight/2)" },
		{ "top", "scrollTo(0,0)" },
		{ "bottom", "scrollTo(0,document.body.scrollHeight)" }
	};
	cef_browser_host_t *h;
	cef_browser_t *b;
	cef_window_info_t info = { 0 };
	cef_browser_settings_t settings = { 0 };
	const char *arg;
	char *cmd, *s;
	double zoom;
	size_t i;
	int tab;

	if (!cur || cur->closing || !*text)
		return;
	if (strchr(":/?", *text)) {
		prompt(text);
		return;
	}
	for (i = 0; i < G_N_ELEMENTS(scroll); i++)
		if (!strcmp(text, scroll[i].key)) {
			script(scroll[i].cmd);
			return;
		}
	b = cur->browser;
	h = cur->host;
	cmd = g_strndup(text, strcspn(text, " "));
	arg = text + strlen(cmd);
	arg += strspn(arg, " ");
	tab = !strcmp(arg, "-t") || g_str_has_prefix(arg, "-t ");
#define IS(x) (!strcmp(cmd, x))
	if (IS("open") || IS("o") || IS("tabnew")) {
		load(tab ? arg + 2 : arg, tab || IS("tabnew"));
	} else if (IS("quickmark-load") || IS("go")) {
		s = markget(tab && arg[2] ? arg + 3 : arg);
		if (s)
			load(s, tab);
		else
			message("Quickmark not found");
		g_free(s);
	} else if (IS("quickmark-save") || IS("quickmark-del")) {
		if (markset(arg, IS("quickmark-del") ? NULL : cur->url))
			message(IS("quickmark-del") ? "Quickmark removed" :
			    "Quickmark saved");
		else
			message("Cannot update quickmark");
	} else if (IS("bookmark-add")) {
		message(bookmark(cur->url) ? "Bookmark saved" : "Cannot bookmark");
	} else if (IS("ext") || IS("extensions")) {
		s = extcmd(arg);
		message(s);
		g_free(s);
	} else if (IS("back")) {
		b->go_back(b);
	} else if (IS("forward")) {
		b->go_forward(b);
	} else if (IS("reload")) {
		b->reload(b);
	} else if (IS("reload!")) {
		b->reload_ignore_cache(b);
	} else if (IS("stop")) {
		b->stop_load(b);
	} else if (IS("tab-next") || IS("tab-prev")) {
		cycle(IS("tab-next"));
	} else if (IS("tab-close")) {
		if (pages->next)
			closetab(cur);
		else
			closeall();
	} else if (IS("undo") && lastclosed) {
		load(lastclosed, 1);
	} else if (IS("insert")) {
		insert = 1;
		refresh();
	} else if (IS("prev") || IS("next")) {
		find(lastfind, IS("next") ? findforward : !findforward, 1);
	} else if (IS("zoom-in") || IS("zoom-out") || IS("zoom-reset")) {
		zoom = h->get_zoom_level(h);
		h->set_zoom_level(h, IS("zoom-reset") ? 0 :
		    zoom + (IS("zoom-in") ? 1 : -1));
	} else if (IS("yank")) {
		gtk_clipboard_set_text(gtk_clipboard_get(GDK_SELECTION_CLIPBOARD),
		    cur->url, -1);
		message("URL copied");
	} else if (IS("paste")) {
		gtk_clipboard_request_text(gtk_clipboard_get(GDK_SELECTION_CLIPBOARD),
		    pasted, NULL);
	} else if (IS("print")) {
		h->print(h);
	} else if (IS("style-toggle")) {
		styles = !styles;
		b->reload(b);
	} else if (IS("inspector") && inspector) {
		info.size = sizeof(info);
		settings.size = sizeof(settings);
		h->show_dev_tools(h, &info, NULL, &settings, NULL);
	} else if (IS("darkmode")) {
		darkmode();
	} else if (IS("js") || IS("images")) {
		toggle(IS("js"));
	} else if (IS("status-toggle") || IS("tabs-toggle") || IS("bars-toggle")) {
		if (!IS("tabs-toggle"))
			showstatus = !showstatus;
		if (!IS("status-toggle"))
			showtabs = !showtabs;
		gtk_widget_set_visible(tabs, showtabs);
		refresh();
	} else if (IS("q") || IS("quit") || IS("wq")) {
		closeall();
	} else if (IS("w") || IS("session-save") || IS("session-load")) {
		session(!IS("session-load"));
	} else if (IS("hint") || IS("hint-download") || IS("hint-image") ||
	    IS("hint-zotero")) {
		hint(cmd, 0);
	} else if (!action(text, cur->url, cur->title)) {
		message("Unknown command");
	}
#undef IS
	g_free(cmd);
}

static int
keyevent(cef_keyboard_handler_t *self, cef_browser_t *browser,
    const cef_key_event_t *ev, cef_event_handle_t event, int *shortcut)
{
	const char *cmd;
	KeySym key;
	size_t len;
	int ctrl, shift;

	DROP(browser);
	if (gtk_widget_get_visible(entry))
		return 1;
	if (!cur || kiosk || ev->type != KEYEVENT_RAWKEYDOWN)
		return 0;
	ctrl = !!(ev->modifiers & EVENTFLAG_CONTROL_DOWN);
	shift = !!(ev->modifiers & EVENTFLAG_SHIFT_DOWN);
	key = XkbKeycodeToKeysym(display, ev->native_key_code, 0, shift);
	if (ctrl && (key == XK_c) && !ev->focus_on_editable_field) {
		command("stop");
		return 1;
	}
	if (key == XK_Escape) {
		chord[0] = insert = 0;
		if (hinting)
			hint(NULL, 27);
		else {
			script("document.activeElement?.blur()");
			find(NULL, 0, 0);
			cur->browser->stop_load(cur->browser);
		}
		refresh();
		return 1;
	}
	if (ctrl && key == XK_Return) {
		prompt(":open ");
		return 1;
	}
	if (key == XK_F11) {
		if (gdk_window_get_state(gtk_widget_get_window(win)) &
		    GDK_WINDOW_STATE_FULLSCREEN)
			gtk_window_unfullscreen(GTK_WINDOW(win));
		else
			gtk_window_fullscreen(GTK_WINDOW(win));
		return 1;
	}
	if (key < 32 || key > 126 ||
	    (ev->modifiers & (EVENTFLAG_ALT_DOWN | EVENTFLAG_COMMAND_DOWN)))
		return 0;
	if (hinting) {
		hint(NULL, key);
		return 1;
	}
	if ((insert || ev->focus_on_editable_field) && !ctrl)
		return 0;
	if (ctrl && ev->focus_on_editable_field && strchr("acvxzy", key))
		return 0;
	len = ctrl ? 0 : strlen(chord);
	if (len >= sizeof(chord) - 1)
		len = 0;
	chord[len++] = key;
	chord[len] = '\0';
	cmd = binding(chord, ctrl);
	if (!cmd || *cmd)
		chord[0] = '\0';
	if (cmd && *cmd)
		command(cmd);
	return cmd != NULL;
}

enum { CLICK = 1, IMAGE, DOWNLOAD, ZOTERO };

static void
hintresult(cef_dev_tools_message_observer_t *self, cef_browser_t *browser,
    int id, int ok, const void *data, size_t size)
{
	cef_dictionary_value_t *root, *result;
	cef_string_userfree_t value;
	cef_string_t key;
	cef_value_t *json;
	GSubprocess *proc;
	char *url, *escaped, *target;
	Tab *t;

	t = lookup(browser);
	DROP(browser);
	if (!t || t != cur || !t->pending || id != t->pending)
		return;
	t->pending = 0;
	if (!ok || !data || !(json = cef_parse_json_buffer(data, size,
	    JSON_PARSER_RFC)))
		return;
	root = json->get_dictionary(json);
	if (!root) {
		DROP(json);
		return;
	}
	key = utf16("result");
	result = root->get_dictionary(root, &key);
	cef_string_clear(&key);
	if (!result) {
		DROP(root);
		DROP(json);
		return;
	}
	key = utf16("value");
	value = result->get_string(result, &key);
	cef_string_clear(&key);
	DROP(result);
	DROP(root);
	DROP(json);
	url = utf8(value);
	if (value)
		cef_string_userfree_free(value);
	if (!g_str_has_prefix(url, "https://") &&
	    !g_str_has_prefix(url, "http://")) {
		message("No web link selected");
	} else if (t->mode == IMAGE) {
		escaped = g_uri_escape_string(url, NULL, FALSE);
		target = g_strconcat("https://yandex.com/images/search?"
		    "rpt=imageview&url=", escaped, NULL);
		load(target, 1);
		g_free(target);
		g_free(escaped);
	} else if (t->mode == ZOTERO) {
		action("zotero-link", url, "");
	} else if (t->mode == DOWNLOAD) {
		proc = g_subprocess_new(G_SUBPROCESS_FLAGS_NONE, NULL,
		    "st", "-e", "yt-dlp", "--", url, NULL);
		if (proc)
			g_object_unref(proc);
		else
			message("Cannot start st and yt-dlp");
	}
	g_free(url);
}

static void
hint(const char *mode, int key)
{
	cef_dictionary_value_t *args;
	cef_string_t method, name, code;
	cef_browser_host_t *host;
	const char *selector;
	char *js;

	if (mode) {
		hinting = !strcmp(mode, "hint-image") ? IMAGE :
		    !strcmp(mode, "hint-zotero") ? ZOTERO :
		    !strcmp(mode, "hint-download") ? DOWNLOAD : CLICK;
		selector = hinting == CLICK ? "a[href],button,input,textarea,"
		    "select,[role=button]" : hinting == IMAGE ? "img" : "a[href]";
		js = g_strdup_printf("(()=>{let n=0;window.surfHints=[];"
		    "for(const a of document.querySelectorAll('%s')){"
		    "let r=a.getBoundingClientRect();if(!r.width||!r.height||"
		    "r.top<0||r.top>=innerHeight||r.left<0||r.left>=innerWidth)"
		    "continue;let e=document.createElement('span');"
		    "e.style.cssText='position:fixed;z-index:2147483647;"
		    "background:#ffedb9;color:#191918;border:1px solid #825b06;"
		    "font:bold 13px monospace;padding:1px 3px;pointer-events:none;"
		    "left:'+r.left+'px;top:'+r.top+'px';"
		    "e.textContent=String.fromCharCode(97+n++);"
		    "document.documentElement.append(e);surfHints.push([a,e]);"
		    "if(n===26)break}})()", selector);
		script(js);
		g_free(js);
		return;
	}
	js = g_strdup_printf("(()=>{let h=window.surfHints||[];"
	    "h.forEach(p=>p[1].remove());let a=h[%d]?.[0];"
	    "delete window.surfHints;if(!a)return '';"
	    "%s})()", key - 'a', hinting == CLICK ?
	    "a.focus();a.click()" : "return a.currentSrc||a.href||''");
	if (hinting == CLICK || key == 27) {
		script(js);
	} else {
		host = cur->host;
		if (!cur->registration)
			cur->registration = host->add_dev_tools_message_observer(
			    host, &observer);
		method = utf16("Runtime.evaluate");
		name = utf16("expression");
		code = utf16(js);
		args = cef_dictionary_value_create();
		args->set_string(args, &name, &code);
		cur->mode = hinting;
		cur->pending = host->execute_dev_tools_method(host, 0,
		    &method, args);
		cef_string_clear(&code);
		cef_string_clear(&name);
		cef_string_clear(&method);
	}
	g_free(js);
	hinting = 0;
}

static int
download(cef_download_handler_t *self, cef_browser_t *browser,
    cef_download_item_t *item, const cef_string_t *filename,
    cef_before_download_callback_t *cb)
{
	cef_string_t dest;
	char *name, *base, *path;

	DROP(browser);
	DROP(item);
	name = utf8(filename);
	base = g_path_get_basename(name);
	path = g_build_filename(g_get_home_dir(), "dl", base, NULL);
	dest = utf16(path);
	cb->cont(cb, &dest, !*name || g_file_test(path, G_FILE_TEST_EXISTS) ||
	    g_file_test(path, G_FILE_TEST_IS_SYMLINK));
	DROP(cb);
	cef_string_clear(&dest);
	g_free(path);
	g_free(base);
	g_free(name);
	return 1;
}

static gboolean
opentab(void *data)
{
	newtab(data);
	return G_SOURCE_REMOVE;
}

static int
popup(cef_life_span_handler_t *self, cef_browser_t *b, cef_frame_t *f,
    int id, const cef_string_t *url, const cef_string_t *name,
    cef_window_open_disposition_t disposition, int gesture,
    const cef_popup_features_t *features, cef_window_info_t *info,
    cef_client_t **cl, cef_browser_settings_t *settings,
    cef_dictionary_value_t **extra, int *nojsaccess)
{
	DROP(b);
	DROP(f);
	if (gesture && url && url->length)
		g_idle_add_full(G_PRIORITY_DEFAULT_IDLE, opentab, utf8(url), g_free);
	return 1;
}

static GdkFilterReturn
property(GdkXEvent *ev, GdkEvent *event, void *data)
{
	XEvent *x = ev;
	Atom atom, type;
	unsigned long n, left;
	unsigned char *s = NULL;
	int fmt;

	if (!cur || x->type != PropertyNotify ||
	    x->xproperty.state != PropertyNewValue)
		return GDK_FILTER_CONTINUE;
	atom = x->xproperty.atom;
	if (atom != go && atom != searchprop)
		return GDK_FILTER_CONTINUE;
	if (XGetWindowProperty(display, xid, atom, 0, 16384, True,
	    AnyPropertyType, &type, &fmt, &n, &left, &s) == Success &&
	    s && !left && fmt == 8 && g_utf8_validate((char *)s, n, NULL)) {
		if (atom == go)
			load((char *)s, 0);
		else
			find((char *)s, 1, 0);
	}
	if (s)
		XFree(s);
	return GDK_FILTER_CONTINUE;
}

static gboolean
deleted(GtkWidget *w, GdkEvent *event, void *data)
{
	closeall();
	return TRUE;
}

static GtkWidget *
label(GtkWidget *box)
{
	GtkWidget *w;

	w = gtk_label_new(NULL);
	gtk_label_set_xalign(GTK_LABEL(w), 0);
	gtk_label_set_ellipsize(GTK_LABEL(w), PANGO_ELLIPSIZE_END);
	gtk_label_set_single_line_mode(GTK_LABEL(w), TRUE);
	gtk_box_pack_start(GTK_BOX(box), w, FALSE, FALSE, 0);
	return w;
}

static void
window(Window embed)
{
	GtkCssProvider *css;
	GdkWindow *w;
	GtkWidget *box;
	size_t i;

	win = embed ? gtk_plug_new(embed) : gtk_window_new(GTK_WINDOW_TOPLEVEL);
	gtk_window_set_default_size(GTK_WINDOW(win), 800, 600);
	display = GDK_DISPLAY_XDISPLAY(gdk_display_get_default());
	gtk_widget_set_visual(win, gdk_x11_screen_lookup_visual(
	    gtk_widget_get_screen(win), XVisualIDFromVisual(
	    DefaultVisual(display, DefaultScreen(display)))));
	g_signal_connect(win, "delete-event", G_CALLBACK(deleted), NULL);
	box = gtk_box_new(GTK_ORIENTATION_VERTICAL, 0);
	gtk_container_add(GTK_CONTAINER(win), box);
	stack = gtk_stack_new();
	gtk_box_pack_start(GTK_BOX(box), stack, TRUE, TRUE, 0);
	tabs = label(box);
	status = label(box);
	menu = gtk_box_new(GTK_ORIENTATION_VERTICAL, 0);
	gtk_box_pack_start(GTK_BOX(box), menu, FALSE, FALSE, 0);
	for (i = 0; i < G_N_ELEMENTS(rows); i++)
		rows[i] = label(menu);
	bar = gtk_event_box_new();
	gtk_widget_add_events(bar, GDK_KEY_PRESS_MASK | GDK_KEY_RELEASE_MASK);
	g_signal_connect(bar, "key-press-event", G_CALLBACK(forwardkey), NULL);
	gtk_box_pack_start(GTK_BOX(box), bar, FALSE, FALSE, 0);
	entry = gtk_entry_new();
	gtk_container_add(GTK_CONTAINER(bar), entry);
	g_signal_connect(entry, "key-press-event", G_CALLBACK(editkey), NULL);
	g_signal_connect(entry, "changed", G_CALLBACK(changed), NULL);
	css = gtk_css_provider_new();
	gtk_css_provider_load_from_data(css,
	    "label, entry { font: 14px monospace; padding: 4px 9px; "
	    "color: @theme_text_color; background: @theme_base_color; "
	    "border-radius: 0; border: none; box-shadow: none; min-height: 20px; }"
	    "#sel { background: @theme_selected_bg_color; "
	    "color: @theme_selected_fg_color; }"
	    "entry { border-top: 1px solid @borders; }", -1, NULL);
	gtk_style_context_add_provider_for_screen(gtk_widget_get_screen(win),
	    GTK_STYLE_PROVIDER(css), GTK_STYLE_PROVIDER_PRIORITY_APPLICATION);
	g_object_unref(css);
	gtk_widget_show(stack);
	gtk_widget_show(box);
	gtk_widget_show(win);
	w = gtk_widget_get_window(win);
	xid = GDK_WINDOW_XID(w);
	display = GDK_WINDOW_XDISPLAY(w);
	uri = XInternAtom(display, "_SURF_URI", False);
	go = XInternAtom(display, "_SURF_GO", False);
	searchprop = XInternAtom(display, "_SURF_FIND", False);
	gdk_window_set_events(w, gdk_window_get_events(w) | GDK_PROPERTY_CHANGE_MASK);
	gdk_window_add_filter(w, property, NULL);
}

/* The block list is immutable while Chromium's IO thread is running. */
static void
blocklist(void)
{
	char *file, *buf, **hosts, **p;

	file = g_build_filename(g_get_user_config_dir(), "surf", "adblock", NULL);
	if (g_file_get_contents(file, &buf, NULL, NULL)) {
		blocked = g_hash_table_new_full(g_str_hash, g_str_equal,
		    g_free, NULL);
		hosts = g_strsplit(buf, "\n", -1);
		for (p = hosts; *p; p++) {
			g_strstrip(*p);
			if (**p && **p != '#' && !strpbrk(*p, " \t"))
				g_hash_table_add(blocked, g_ascii_strdown(*p, -1));
		}
		g_strfreev(hosts);
		g_free(buf);
	}
	g_free(file);
}

static cef_resource_request_handler_t *
resource(cef_request_handler_t *self, cef_browser_t *browser,
    cef_frame_t *frame, cef_request_t *request, int navigation,
    int download, const cef_string_t *initiator, int *disable)
{
	cef_string_userfree_t value;
	const char *host;
	GUri *parsed;
	char *url;

	if (browser)
		DROP(browser);
	if (frame)
		DROP(frame);
	value = request->get_url(request);
	DROP(request);
	url = utf8(value);
	cef_string_userfree_free(value);
	parsed = g_uri_parse(url, G_URI_FLAGS_ENCODED, NULL);
	g_free(url);
	if (!parsed)
		return NULL;
	host = g_uri_get_host(parsed);
	while (host && *host) {
		if (g_hash_table_contains(blocked, host)) {
			*disable = 1;
			break;
		}
		host = strchr(host, '.');
		if (host)
			host++;
	}
	g_uri_unref(parsed);
	return NULL;
}

static void
inject(cef_frame_t *frame, const char *path, int css)
{
	cef_string_t code;
	char *data, *escaped, *js;

	if (!g_file_get_contents(path, &data, NULL, NULL))
		return;
	if (css) {
		escaped = g_uri_escape_string(data, NULL, FALSE);
		js = g_strdup_printf("(()=>{let s=new CSSStyleSheet();"
		    "s.replaceSync(decodeURIComponent('%s'));"
		    "document.adoptedStyleSheets=[...document.adoptedStyleSheets,"
		    "s]})()", escaped);
		g_free(escaped);
		g_free(data);
		data = js;
	}
	if (*data) {
		code = utf16(data);
		frame->execute_java_script(frame, &code, NULL, 1);
		cef_string_clear(&code);
	}
	g_free(data);
}

static void
loaded(cef_load_handler_t *self, cef_browser_t *browser, cef_frame_t *frame,
    int statuscode)
{
	static const char *sites[] = {
		"archlinux.org", "arcolinux.info", "arcolinuxforum.com",
		"suckless.org", "wikipedia.org"
	};
	GUri *parsed;
	const char *host;
	char *path;
	size_t i;
	Tab *t;

	t = lookup(browser);
	DROP(browser);
	if (!t || !frame->is_main(frame))
		goto done;
	parsed = g_uri_parse(t->url, G_URI_FLAGS_ENCODED, NULL);
	if (!parsed)
		goto done;
	host = g_uri_get_host(parsed);
	if (host && (!strcmp(g_uri_get_scheme(parsed), "https") ||
	    !strcmp(g_uri_get_scheme(parsed), "http"))) {
		if (statuscode >= 200 && statuscode < 400)
			history(t);
		inject(frame, scriptfile, 0);
		if (stylefile && styles)
			inject(frame, stylefile, 1);
		for (i = 0; styles && !stylefile && i < G_N_ELEMENTS(sites); i++) {
			if (!g_str_has_suffix(host, sites[i]))
				continue;
			if (strcmp(host, sites[i]) && (strlen(host) <= strlen(sites[i])
			    || host[strlen(host) - strlen(sites[i]) - 1] != '.'))
				continue;
			path = g_strdup_printf("%s/surf/styles/%s.css",
			    g_get_user_config_dir(), sites[i]);
			inject(frame, path, 1);
			g_free(path);
		}
		if (!strcmp(host, "youtube.com") ||
		    g_str_has_suffix(host, ".youtube.com")) {
			path = g_build_filename(g_get_user_config_dir(),
			    "qutebrowser", "greasemonkey", "yt-ads.js", NULL);
			inject(frame, path, 0);
			g_free(path);
		}
	}
	g_uri_unref(parsed);
done:
	DROP(frame);
}

static void
switches(cef_app_t *self, const cef_string_t *type, cef_command_line_t *cmd)
{
	cef_string_t key, val;
	char *paths;

	if (type && type->length) {
		DROP(cmd);
		return;
	}
	if (!diskcache) {
		key = utf16("disable-http-cache");
		cmd->append_switch(cmd, &key);
		cef_string_clear(&key);
	}
	if ((paths = extswitch())) {
		key = utf16("load-extension");
		val = utf16(paths);
		cmd->append_switch_with_value(cmd, &key, &val);
		cef_string_clear(&key);
		cef_string_clear(&val);
		g_free(paths);
	}
	DROP(cmd);
}

static int
relaunch(cef_browser_process_handler_t *self, cef_command_line_t *cmd,
    const cef_string_t *cwd)
{
	cef_string_list_t args;
	cef_string_t arg = { 0 };
	char *url;
	size_t n;

	args = cef_string_list_alloc();
	cmd->get_arguments(cmd, args);
	DROP(cmd);
	n = cef_string_list_size(args);
	if (n)
		cef_string_list_value(args, n - 1, &arg);
	url = utf8(&arg);
	load(url, 1);
	gtk_window_present(GTK_WINDOW(win));
	g_free(url);
	cef_string_clear(&arg);
	cef_string_list_free(args);
	return 1;
}

static cef_browser_process_handler_t *
getprocess(cef_app_t *self)
{
	return &process;
}

int
main(int argc, char **argv)
{
	cef_main_args_t args = { argc, argv };
	cef_settings_t settings = { 0 };
	Window embed = 0;
	const char *hash;
	char *dir, *end;
	double zoom;
	int c, code, printid = 0, full = 0;

	hash = cef_api_hash(CEF_API_VERSION, 0);
	if (!hash || strcmp(hash, CEF_API_HASH_PLATFORM))
		errx(1, "CEF API mismatch");
	app.on_before_command_line_processing = switches;
	app.get_browser_process_handler = getprocess;
	process.on_already_running_app_relaunch = relaunch;
	code = cef_execute_process(&args, &app, NULL);
	if (code >= 0)
		_exit(code);
	while ((c = getopt(argc, argv, "C:dDe:fFiIkKmMnNr:sSu:vwz:")) != -1) {
		switch (c) {
		case 'C': stylefile = optarg; break;
		case 'd': case 'D': diskcache = c == 'D'; break;
		case 'k': case 'K': kiosk = c == 'K'; break;
		case 'm': case 'M': styles = c == 'M'; break;
		case 'n': case 'N': inspector = c == 'N'; break;
		case 'r': scriptfile = optarg; break;
		case 'u':
			cef_string_clear(&settings.user_agent);
			settings.user_agent = utf16(optarg);
			break;
		case 'z':
			zoom = g_ascii_strtod(optarg, &end);
			if (*end || !(zoom >= 0.25 && zoom <= 5))
				errx(1, "expected zoom factor from 0.25 to 5");
			initialzoom = log(zoom) / log(1.2);
			break;
		case 'e': embed = strtoul(optarg, NULL, 0); break;
		case 'f': case 'F': full = c == 'F'; break;
		case 'i': case 'I': noimages = c == 'i'; break;
		case 's': case 'S': nojs = c == 's'; break;
		case 'w': printid = 1; break;
		case 'v': puts("surf CEF " CEF_VERSION); return 0;
		default:
			errx(1, "usage: surf [-dDfFiIkKmMnNsSvw] [-e xid] "
			    "[-C css] [-r script] [-u agent] [-z zoom] [uri]");
		}
	}
	dir = g_build_filename(g_get_user_config_dir(), "surf", NULL);
	if (g_mkdir_with_parents(dir, 0700) < 0)
		err(1, "%s", dir);
	historyfile = g_build_filename(dir, "history.txt", NULL);
	if (!scriptfile)
		scriptfile = g_build_filename(dir, "script.js", NULL);
	g_free(dir);
	blocklist();
	dir = g_build_filename(g_get_user_data_dir(), "surf", "cef", NULL);
	settings.size = sizeof(settings);
	settings.root_cache_path = utf16(dir);
	settings.cache_path = utf16(dir);
	settings.resources_dir_path = utf16(CEFLIB);
	settings.locales_dir_path = utf16(CEFLIB "/locales");
	settings.persist_session_cookies = 1;
	settings.log_severity = LOGSEVERITY_WARNING;
	g_free(dir);
	if (!cef_initialize(&args, &settings, &app, NULL)) {
		code = cef_get_exit_code();
		return code == CEF_RESULT_CODE_NORMAL_EXIT_PROCESS_NOTIFIED ? 0 : code;
	}
	cef_string_clear(&settings.user_agent);
	cef_string_clear(&settings.root_cache_path);
	cef_string_clear(&settings.cache_path);
	cef_string_clear(&settings.resources_dir_path);
	cef_string_clear(&settings.locales_dir_path);
	gtk_init(NULL, NULL);
	window(embed);
	if (printid) {
		printf("%lu\n", xid);
		fflush(stdout);
	}
	if (full)
		gtk_window_fullscreen(GTK_WINDOW(win));
	client.get_life_span_handler = getlife;
	client.get_load_handler = getloads;
	loads.on_load_end = loaded;
	if (blocked) {
		client.get_request_handler = getrequests;
		requests.get_resource_request_handler = resource;
	}
	client.get_display_handler = getscreen;
	client.get_keyboard_handler = getkeyboard;
	client.get_focus_handler = getfocushandler;
	focushandler.on_set_focus = setfocus;
	client.get_download_handler = getdownloads;
	life.on_before_close = closed;
	life.on_before_popup = popup;
	screen.on_address_change = address;
	screen.on_title_change = titlechanged;
	keyboard.on_pre_key_event = keyevent;
	downloads.on_before_download = download;
	observer.on_dev_tools_method_result = hintresult;
	if (optind == argc)
		session(0);
	if (!cur)
		load(argv[optind], 1);
	cef_run_message_loop();
	cef_shutdown();
	if (blocked)
		g_hash_table_unref(blocked);
	return 0;
}
