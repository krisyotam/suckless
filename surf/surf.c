/* See LICENSE. Surf, a keyboard-driven CEF client for X11. */
#include <X11/XKBlib.h>
#include <X11/Xatom.h>
#include <err.h>
#include <ftw.h>
#include <gdk/gdkx.h>
#include <glib-unix.h>
#include <gtk/gtk.h>
#include <gtk/gtkx.h>
#include <math.h>
#include <sqlite3.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

#include <include/capi/cef_app_capi.h>
#include <include/capi/cef_browser_capi.h>
#include <include/capi/cef_client_capi.h>
#include <include/capi/cef_parser_capi.h>
#include <include/capi/views/cef_browser_view_capi.h>
#include <include/capi/views/cef_window_capi.h>
#include <include/cef_api_hash.h>
#include <include/cef_version.h>

#include "actions.h"
#include "addons.h"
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
	cef_window_t *window;
	GtkWidget *view;
	GtkWidget *button;
	GdkPixbuf *icon;
	int hover;
	int hoverclose;
	int tone;
	char *url;
	char *title;
	cef_registration_t *registration;
	int pending;
	int mode;
	int closing;
	int pinned;
	unsigned int serial;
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
static void newtab(const char *url, int background);
static void selecttab(Tab *tab);
static void closetab(Tab *t);
static void focus(void);
static void hidepanel(void);
static void showpanel(GtkWidget *button, const char *url);
static gboolean opentab(void *data);
static void refresh(void);
static const char *stripcolor(void);
static void paintmenu(void);
static void find(const char *text, int forward, int next);
static void closeall(void);
static void restorejs(void);
static void hint(const char *mode, int key);

static GtkWidget *win, *stack, *bar, *entry, *status, *tabs, *menu;
static GtkWidget *rows[24], *heading;
enum { NORMAL, INCOG, TOR, I2P };
enum { ROW = 26, ICON = 16, MINWIDTH = 72, MAXWIDTH = 244 };
static const char *modes[] = { "", "INCOG", "TOR", "I2P" };
static int private, proxied;
static char temporary[] = "/dev/shm/surf-XXXXXX", *harden;
static void openwindow(const char *mode, const char *text);
static GtkWidget *names[G_N_ELEMENTS(rows)], *urls[G_N_ELEMENTS(rows)];
static char *lastfind, *lastclosed;
static int nchoices, selected, cycling, findforward, insert, hinting;
static int showstatus, showtabs, quitting, nojs, noimages;
static int restarting;
static char *executable;
static unsigned int timeout, generation;
static Display *display;
static Window xid;
static Atom uri, go, searchprop;
static GList *pages;
static Tab *cur, *previous;
static int count, passthrough;
static char chord[8];
static char *scriptfile, *stylefile, *historyfile;
static int styles = 1, diskcache, inspector = 1, kiosk;
static double initialzoom;
static GHashTable *blocked, *jsorigins;
static int customagent;
static cef_dev_tools_message_observer_t observer = {
	.base = BASE(cef_dev_tools_message_observer_t)
};
static cef_app_t app = { .base = BASE(cef_app_t) };
static cef_client_t client = { .base = BASE(cef_client_t) };
static cef_browser_process_handler_t process = {
	.base = BASE(cef_browser_process_handler_t)
};
HANDLER(cef_keyboard_handler_t, keyboard)
HANDLER(cef_input_handler_t, mouse)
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

/* The same X11 root property drives Folio in qutebrowser. */
static GtkCssProvider *folio;
static Atom appearance;
static int dark = -1;

static void
runjs(cef_frame_t *frame, const char *js)
{
	cef_string_t code;

	code = utf16(js);
	frame->execute_java_script(frame, &code, NULL, 1);
	cef_string_clear(&code);
}

static char *theme, *sheet;

int
samestyle(const char *name)
{
	return !g_strcmp0(name, theme);
}

void
setstyle(const char *name, const char *js)
{
	cef_frame_t *frame;
	GList *p;
	Tab *t;

	g_free(theme);
	g_free(sheet);
	theme = *name ? g_strdup(name) : NULL;
	sheet = *js ? g_strdup(js) : NULL;
	if (!sheet)
		js = "document.adoptedStyleSheets="
		    "document.adoptedStyleSheets.filter(s=>!s.surfTheme)";
	for (p = pages; p; p = p->next) {
		t = p->data;
		if (t->closing || (!g_str_has_prefix(t->url, "https://") &&
		    !g_str_has_prefix(t->url, "http://")))
			continue;
		if ((frame = t->browser->get_main_frame(t->browser))) {
			runjs(frame, js);
			DROP(frame);
		}
	}
}

static void
blank(cef_frame_t *frame)
{
	runjs(frame, private ?
	    "if(location.href==='about:blank')"
	    "document.documentElement.style.backgroundColor='#0c0c0c'" : dark ?
	    "if(location.href==='about:blank')"
	    "document.documentElement.style.backgroundColor='#161616'" :
	    "if(location.href==='about:blank')"
	    "document.documentElement.style.backgroundColor='#ffffff'");
}

static int forced;

static void
emulate(Tab *t, const char *commandname, const char *params)
{
	cef_dictionary_value_t *args;
	cef_string_t method;
	cef_value_t *json;

	json = cef_parse_json_buffer(params, strlen(params), JSON_PARSER_RFC);
	if (!json)
		return;
	args = json->get_dictionary(json);
	method = utf16(commandname);
	if (args)
		t->host->execute_dev_tools_method(t->host, 0, &method, args);
	cef_string_clear(&method);
	DROP(json);
}

static void
documentstart(Tab *t)
{
	cef_dictionary_value_t *args;
	cef_string_t method, key, source;

	if (!harden)
		return;
	method = utf16("Page.addScriptToEvaluateOnNewDocument");
	key = utf16("source");
	source = utf16(harden);
	args = cef_dictionary_value_create();
	args->set_string(args, &key, &source);
	t->host->execute_dev_tools_method(t->host, 0, &method, args);
	cef_string_clear(&source);
	cef_string_clear(&key);
	cef_string_clear(&method);
}

static void
media(Tab *t)
{
	emulate(t, "Emulation.setEmulatedMedia", dark && !proxied ?
	    "{\"features\":[{\"name\":\"prefers-color-scheme\","
	    "\"value\":\"dark\"}]}" :
	    "{\"features\":[{\"name\":\"prefers-color-scheme\","
	    "\"value\":\"light\"}]}");
}

static void
scheme(void)
{
	cef_request_context_t *ctx;
	cef_frame_t *frame;
	unsigned char *s = NULL;
	unsigned long n, left;
	int fmt, night = 0;
	char *style;
	Atom type;
	GList *p;
	Tab *t;

	if (XGetWindowProperty(display, DefaultRootWindow(display), appearance,
	    0, 16, False, AnyPropertyType, &type, &fmt, &n, &left, &s) ==
	    Success && s && fmt == 8)
		night = !strcmp(g_strstrip((char *)s), "dark");
	if (s)
		XFree(s);
	if (private)
		night = 1;
	if (night == dark)
		return;
	dark = night;
	style = g_strdup_printf(
	    "@define-color paper %s; @define-color ink %s;"
	    "@define-color panel %s; @define-color text %s;"
	    "@define-color edge %s; @define-color stripe %s;"
	    "@define-color selected %s; @define-color muted %s;"
	    "@define-color link %s;"
	    "label, entry {font: 13px monospace; padding: 1px 5px;"
	    "color: @text; background: @paper; border-radius: 0;"
	    "border: none; box-shadow: none; min-height: 18px;}"
	    "#tabs, #status, #message {color: @ink; background: @panel;}"
	    "#tabs {color: @muted; background: %s; padding: 0 2px; min-height: 26px;}"
	    "#tabs scrolledwindow, #tabs viewport, #tabs box {"
	    "background: transparent; border: 0; box-shadow: none;}"
	    "#tabs #addon {min-height: 22px; min-width: 24px; margin: 2px 1px;"
	    "padding: 0; box-shadow: none; background: transparent;"
	    "border: none; border-radius: 6px; transition: none;}"
	    "#tabs #addon:hover {background: alpha(@paper,0.48);}"
	    "#insert {color: %s; background: %s;}"
	    "#pass {color: @link; background: %s;}"
	    "#completion {background: @stripe;}"
	    "#category {background: @panel; color: @ink; font-weight: bold;"
	    "border: 1px solid @edge; border-width: 1px 0; padding: 0 5px;}"
	    "#completion #even label {background: @stripe;}"
	    "#completion #sel label {color: @text; background: @selected;"
	    "border: 1px solid @edge; border-width: 1px 0; padding: 0 5px;}"
	    "entry {border-top: 1px solid @edge; caret-color: @text;}"
	    "entry selection, menuitem:hover {color: @text; background: @selected;}"
	    "menu, menuitem, tooltip {color: @text; background: @paper;}",
	    dark ? "#161616" : "#ffffff", dark ? "#e6e6e3" : "#191918",
	    dark ? "#262628" : "#f7f7f6", dark ? "#f1f1f1" : "#191918",
	    dark ? "#5c5c5c" : "#cccccc", dark ? "#1d1d1d" : "#fafafa",
	    dark ? "#363636" : "#ececec", dark ? "#b4b4b1" : "#626260",
	    dark ? "#91c8ff" : "#075eb5", stripcolor(),
	    dark ? "#7ee2a8" : "#137333",
	    dark ? "#203a2c" : "#e6f4eb", dark ? "#20354b" : "#e2effc");
	if (private) {
		char *normal;

		normal = style;
		style = g_strdup_printf("%s"
		    "#tabs, #message, #status, entry {background:#141414;"
		    "color:#d0d0d0; border-color:%s;}"
		    "#tabs {color:#9a9a9a; border-bottom:1px solid %s;}"
		    "#status {color:#7fb07f;}"
		    "#completion, #completion #even label {background:#101010;}"
		    "#completion label {background:#0c0c0c; color:#d0d0d0;}"
		    "#completion #category {color:#7fb07f; background:#141414;"
		    "border-color:%s;}"
		    "#completion #sel label {background:#141414; color:#d0d0d0;"
		    "border-color:#262626;}"
		    "#insert {background:#1d2b1d; color:#d0d0d0;}"
		    "#pass {background:%s; color:#d0d0d0;}",
		    normal, proxied ? "#9b6fc0" : "#8a8a8a",
		    proxied ? "#9b6fc0" : "#8a8a8a",
		    proxied ? "#9b6fc0" : "#8a8a8a",
		    proxied ? "#2b1f38" : "#262626");
		g_free(normal);
	}
	gtk_css_provider_load_from_data(folio, style, -1, NULL);
	g_free(style);
	ctx = cef_request_context_get_global_context();
	ctx->set_chrome_color_scheme(ctx, dark && !proxied ? CEF_COLOR_VARIANT_DARK :
	    CEF_COLOR_VARIANT_LIGHT, 0);
	DROP(&ctx->base);
	for (p = pages; p; p = p->next) {
		t = p->data;
		if (t->closing)
			continue;
		media(t);
		if (!strcmp(t->url, "about:blank") &&
		    (frame = t->browser->get_main_frame(t->browser))) {
			blank(frame);
			DROP(frame);
		}
	}
	refresh();
	paintmenu();
}

static GdkFilterReturn
appearancechange(GdkXEvent *event, GdkEvent *unused, void *data)
{
	XEvent *x = event;

	if (x->type == PropertyNotify && x->xproperty.atom == appearance)
		scheme();
	return GDK_FILTER_CONTINUE;
}

static void
watchtheme(void)
{
	GdkWindow *root;

	folio = gtk_css_provider_new();
	gtk_style_context_add_provider_for_screen(gtk_widget_get_screen(win),
	    GTK_STYLE_PROVIDER(folio), GTK_STYLE_PROVIDER_PRIORITY_APPLICATION);
	gtk_widget_set_name(menu, "completion");
	gtk_widget_set_name(heading, "category");
	gtk_widget_set_name(tabs, "tabs");
	gtk_widget_set_name(status, "status");
	appearance = XInternAtom(display, "_SRS_APPEARANCE", False);
	root = gdk_get_default_root_window();
	gdk_window_set_events(root, gdk_window_get_events(root) |
	    GDK_PROPERTY_CHANGE_MASK);
	gdk_window_add_filter(root, appearancechange, NULL);
	scheme();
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
		newtab(url, tab == 2);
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

/* The tab strip and extension actions share one row. */
static GtkWidget *strip, *pagesbox;
static Tab *dragtab;
static int dragstart, dragoffset, dragx;
static unsigned int dragtimer;
static char *addonpaths;
static cef_registration_t *installs, *pins;
static cef_preference_manager_t *addonprefs;
static GHashTable *installed;
static unsigned int addonidle;
static GtkWidget *panel, *anchor, *nextbutton;
static cef_browser_t *panelbrowser;
static cef_browser_host_t *panelhost;
static cef_client_t panelclient = { .base = BASE(cef_client_t) };
static int dismissing;
static int panelfocus, measurewidth;
enum { PANELMIN = 240 };
static const cef_size_t panelmax = { 620, 720 };

/* Chrome may create a native window for an extension's tabs.create().
 * Redirect those navigations into the same Surf window. */
static cef_client_t auxiliary = { .base = BASE(cef_client_t) };
HANDLER(cef_request_handler_t, auxrequest)
HANDLER(cef_life_span_handler_t, auxlife)
static GList *auxwindows;

static cef_client_t *
defaultclient(cef_browser_process_handler_t *self)
{
	return &auxiliary;
}

static void
auxcreated(cef_life_span_handler_t *self, cef_browser_t *b)
{
	auxwindows = g_list_prepend(auxwindows, b);
}

static void
auxclosed(cef_life_span_handler_t *self, cef_browser_t *b)
{
	cef_browser_t *other;
	GList *p;

	for (p = auxwindows; p; p = p->next) {
		other = p->data;
		if (b->get_identifier(b) == other->get_identifier(other)) {
			auxwindows = g_list_delete_link(auxwindows, p);
			DROP(other);
			break;
		}
	}
	DROP(b);
	if (quitting && !pages && !panelhost && !auxwindows)
		cef_quit_message_loop();
}

static int
auxbrowse(cef_request_handler_t *self, cef_browser_t *b, cef_frame_t *frame,
    cef_request_t *request, int gesture, int redirect)
{
	cef_string_userfree_t addr;
	cef_browser_host_t *host;
	char *url;
	int route;

	addr = request->get_url(request);
	url = utf8(addr);
	cef_string_userfree_free(addr);
	route = frame->is_main(frame) && !redirect &&
	    (g_str_has_prefix(url, "https://") ||
	    g_str_has_prefix(url, "http://") ||
	    g_str_has_prefix(url, "chrome-extension://"));
	if (route) {
		/* Apply Surf's popup rule to automatic install/welcome tabs too. */
		if (gesture || panelhost)
			g_idle_add_full(G_PRIORITY_DEFAULT_IDLE, opentab, url,
			    g_free);
		else
			g_free(url);
		host = b->get_host(b);
		host->close_browser(host, 1);
		DROP(host);
	} else {
		g_free(url);
	}
	DROP(request);
	DROP(frame);
	DROP(b);
	return route;
}

typedef struct {
	cef_download_image_callback_t callback;
	int refs;
	int browser;
	unsigned int serial;
} Favicon;

static void
iconretain(cef_base_ref_counted_t *base)
{
	g_atomic_int_inc(&((Favicon *)base)->refs);
}

static int
iconrelease(cef_base_ref_counted_t *base)
{
	if (!g_atomic_int_dec_and_test(&((Favicon *)base)->refs))
		return 0;
	g_free(base);
	return 1;
}

/* Some sites send a single solid light or dark glyph. Keep colored and
 * opaque images unchanged when the desktop appearance switches. */
static int
icontone(GdkPixbuf *pix)
{
	const guchar *p;
	int x, y, light = 1, shade = 1, clear = 0;

	if (gdk_pixbuf_get_n_channels(pix) != 4)
		return 0;
	for (y = 0; y < gdk_pixbuf_get_height(pix); y++) {
		p = gdk_pixbuf_read_pixels(pix) + y * gdk_pixbuf_get_rowstride(pix);
		for (x = 0; x < gdk_pixbuf_get_width(pix); x++, p += 4) {
			if (p[3] < 64) {
				clear++;
				continue;
			}
			if (p[0] < 192 || p[1] < 192 || p[2] < 192)
				light = 0;
			if (p[0] > 86 || p[1] > 86 || p[2] > 86)
				shade = 0;
			if (!light && !shade)
				return 0;
		}
	}
	return clear ? light - shade : 0;
}

static void
iconready(cef_download_image_callback_t *self, const cef_string_t *url,
    int statuscode, cef_image_t *image)
{
	Favicon *request = (Favicon *)self;
	cef_binary_value_t *bitmap;
	GdkPixbuf *pix;
	Tab *t;
	GList *p;
	int w, h;
	size_t size;

	if (!image)
		return;
	for (p = pages; p; p = p->next) {
		t = p->data;
		if (t->closing || t->browser->get_identifier(t->browser) !=
		    request->browser || t->serial != request->serial)
			continue;
		bitmap = image->get_as_bitmap(image, 1, CEF_COLOR_TYPE_RGBA_8888,
		    CEF_ALPHA_TYPE_POSTMULTIPLIED, &w, &h);
		if (!bitmap)
			break;
		if (w > 0 && w <= 128 && h > 0 && h <= 128) {
			size = w * h * 4;
			pix = gdk_pixbuf_new(GDK_COLORSPACE_RGB, TRUE, 8, w, h);
			if (bitmap->get_data(bitmap, gdk_pixbuf_get_pixels(pix),
			    size, 0) == size) {
				g_clear_object(&t->icon);
				t->icon = gdk_pixbuf_scale_simple(pix, ICON, ICON,
				    GDK_INTERP_BILINEAR);
				t->tone = icontone(t->icon);
				gtk_widget_queue_draw(t->button);
			}
			g_object_unref(pix);
		}
		DROP(bitmap);
		break;
	}
	DROP(image);
}

static void
favicon(cef_display_handler_t *self, cef_browser_t *b, cef_string_list_t urls)
{
	Favicon *request;
	cef_string_t url = { 0 };
	Tab *t;

	t = lookup(b);
	if (t && !t->closing && !proxied && cef_string_list_size(urls) &&
	    cef_string_list_value(urls, 0, &url)) {
		request = g_new0(Favicon, 1);
		request->callback.base = (cef_base_ref_counted_t)
		    BASE(cef_download_image_callback_t);
		request->callback.base.add_ref = iconretain;
		request->callback.base.release = iconrelease;
		request->callback.on_download_image_finished = iconready;
		request->refs = 1;
		request->browser = b->get_identifier(b);
		request->serial = ++t->serial;
		t->host->download_image(t->host, &url, 1, 16, 0, &request->callback);
		cef_string_clear(&url);
	}
	DROP(b);
}

static void
hidepanel(void)
{
	if (!panelhost || dismissing)
		return;
	dismissing = 1;
	gtk_widget_hide(panel);
	panelhost->close_browser(panelhost, 1);
}

static void
panelclosed(void)
{
	GtkWidget *button;
	Addon *a;

	button = nextbutton;
	nextbutton = NULL;
	gtk_widget_destroy(panel);
	DROP(panelhost);
	DROP(panelbrowser);
	panel = anchor = NULL;
	panelhost = NULL;
	panelbrowser = NULL;
	dismissing = 0;
	if (!pages && !auxwindows) {
		cef_quit_message_loop();
	} else if (button && cur && !quitting && showtabs) {
		a = g_object_get_data(G_OBJECT(button), "addon");
		showpanel(button, a->popup);
	} else if (panelfocus && !quitting && !gtk_widget_get_visible(entry)) {
		focus();
	}
	panelfocus = 0;
}

static void
placepanel(int width, int height)
{
	int x, y, right, top, w, h;

	gdk_window_get_origin(gtk_widget_get_window(win), &x, &y);
	w = gtk_widget_get_allocated_width(win);
	h = gtk_widget_get_allocated_height(win);
	gtk_widget_translate_coordinates(anchor, win,
	    gtk_widget_get_allocated_width(anchor),
	    gtk_widget_get_allocated_height(anchor), &right, &top);
	width = MIN(width, w);
	height = MIN(height, MAX(1, h - top - 4));
	gtk_window_move(GTK_WINDOW(panel), x + CLAMP(right - width, 0,
	    w - width), y + top + 2);
	gtk_window_resize(GTK_WINDOW(panel), width, height);
	if (panelhost)
		XResizeWindow(display, panelhost->get_window_handle(panelhost),
		    width, height);
}

static int
panelresize(cef_display_handler_t *self, cef_browser_t *browser,
    const cef_size_t *size)
{
	cef_size_t min = { size->width, 70 };

	DROP(browser);
	if (panelhost && !dismissing) {
		/* Fixed-width popups can report the minimum once their
		 * contents switch to absolute positioning. */
		if (measurewidth && size->width > PANELMIN) {
			measurewidth = 0;
			panelhost->set_auto_resize_enabled(panelhost, 0, &min,
			    &panelmax);
			panelhost->set_auto_resize_enabled(panelhost, 1, &min,
			    &panelmax);
		}
		placepanel(size->width, size->height);
	}
	return 1;
}

static GdkFilterReturn
panelout(GdkXEvent *event, GdkEvent *unused, void *data)
{
	XEvent *x = event;

	if (x->type == FocusOut && x->xfocus.mode == NotifyNormal &&
	    x->xfocus.detail != NotifyInferior)
		hidepanel();
	return GDK_FILTER_CONTINUE;
}

static int
pageclick(cef_input_handler_t *self, cef_browser_t *browser,
    const cef_mouse_input_event_t *event)
{
	DROP(browser);
	if (panelhost && event->type == CEF_MOUSE_EVENT_DOWN) {
		panelfocus = 1;
		hidepanel();
	}
	return 0;
}

static gboolean
blankclick(GtkWidget *w, GdkEventButton *ev, void *data)
{
	if (panelhost) {
		panelfocus = 1;
		hidepanel();
	}
	return FALSE;
}

static void
showpanel(GtkWidget *button, const char *url)
{
	cef_browser_settings_t settings = { 0 };
	cef_window_info_t info = { 0 };
	cef_size_t min = { PANELMIN, 70 };
	cef_string_t addr;
	XWindowAttributes attrs;

	/* The popup resolves its active tab through Chromium, not GtkStack. */
	if (cur->window)
		cur->window->activate(cur->window);
	anchor = button;
	measurewidth = g_object_get_data(G_OBJECT(button), "store") != NULL;
	panel = gtk_window_new(GTK_WINDOW_POPUP);
	gtk_window_set_transient_for(GTK_WINDOW(panel), GTK_WINDOW(win));
	gtk_widget_set_visual(panel, gtk_widget_get_visual(win));
	gtk_window_set_default_size(GTK_WINDOW(panel), 360, 480);
	gtk_widget_realize(panel);
	gtk_widget_add_events(panel, GDK_FOCUS_CHANGE_MASK);
	gdk_window_add_filter(gtk_widget_get_window(panel), panelout, NULL);
	placepanel(360, 480);
	gtk_widget_show(panel);
	info.size = sizeof(info);
	info.runtime_style = CEF_RUNTIME_STYLE_ALLOY;
	info.parent_window = GDK_WINDOW_XID(gtk_widget_get_window(panel));
	if (XGetWindowAttributes(display, info.parent_window, &attrs))
		XSelectInput(display, info.parent_window,
		    attrs.your_event_mask | FocusChangeMask);
	info.bounds.width = 360;
	info.bounds.height = 480;
	settings.size = sizeof(settings);
	addr = utf16(url);
	XSync(display, False);
	panelbrowser = cef_browser_host_create_browser_sync(&info, &panelclient,
	    &addr, &settings, NULL, NULL);
	cef_string_clear(&addr);
	if (!panelbrowser) {
		gtk_widget_destroy(panel);
		panel = anchor = NULL;
		message("Cannot open extension popup");
		return;
	}
	panelhost = panelbrowser->get_host(panelbrowser);
	panelhost->set_auto_resize_enabled(panelhost, 1, &min, &panelmax);
	panelhost->set_focus(panelhost, 1);
}

static gboolean
addonpress(GtkWidget *button, GdkEventButton *ev, void *data)
{
	Addon *a = data;

	if (ev->type != GDK_BUTTON_PRESS || !cur || cur->closing)
		return FALSE;
	if (ev->button == 1 && a->popup && panelhost) {
		if (anchor != button)
			nextbutton = button;
		else
			panelfocus = 1;
		hidepanel();
		return TRUE;
	}
	if (ev->button == 1 && a->popup)
		showpanel(button, a->popup);
	else if (ev->button == 1 || ev->button == 3)
		newtab(a->options ? a->options : a->details, 0);
	else
		return FALSE;
	return TRUE;
}

static GtkWidget *
addbutton(const char *path, const char *id)
{
	GdkPixbuf *pix;
	GtkWidget *button, *icon;
	Addon *a;

	if (!(a = addonread(path, id)))
		return NULL;
	pix = a->icon ? gdk_pixbuf_new_from_file_at_scale(a->icon,
	    16, 16, TRUE, NULL) : NULL;
	if (pix) {
		icon = gtk_image_new_from_pixbuf(pix);
		g_object_unref(pix);
	} else {
		icon = gtk_image_new_from_icon_name("application-x-addon",
		    GTK_ICON_SIZE_MENU);
	}
	button = gtk_button_new();
	gtk_widget_set_focus_on_click(button, FALSE);
	gtk_widget_set_name(button, "addon");
	gtk_widget_set_tooltip_text(button, a->name);
	gtk_container_add(GTK_CONTAINER(button), icon);
	g_object_set_data_full(G_OBJECT(button), "addon", a, addonfree);
	g_signal_connect(button, "button-press-event",
	    G_CALLBACK(addonpress), a);
	gtk_box_pack_start(GTK_BOX(tabs), button, FALSE, FALSE, 0);
	if (id)
		g_object_set_data_full(G_OBJECT(button), "store",
		    g_strdup(path), g_free);
	gtk_widget_show_all(button);
	return button;
}

/* Chromium stores a relative ID/version path for profile installations.
 * Never pass these directories back to --load-extension. */
static char *
storepath(cef_dictionary_value_t *ext, const char *id, int *disabled)
{
	cef_string_userfree_t value;
	cef_string_t key;
	cef_list_value_t *reasons;
	char *path, *dir = NULL;

	if (strlen(id) != 32 || strspn(id, "abcdefghijklmnop") != 32)
		return NULL;
	key = utf16("disable_reasons");
	reasons = ext->get_list(ext, &key);
	*disabled = reasons ? reasons->get_size(reasons) != 0 :
	    ext->get_int(ext, &key) != 0;
	if (reasons)
		DROP(reasons);
	cef_string_clear(&key);
	key = utf16("path");
	value = ext->get_string(ext, &key);
	cef_string_clear(&key);
	if (!value)
		return NULL;
	path = utf8(value);
	cef_string_userfree_free(value);
	if (!strncmp(path, id, 32) && path[32] == '/' && path[33] &&
	    !strchr(path + 33, '/') && strcmp(path + 33, ".") &&
	    strcmp(path + 33, ".."))
		dir = g_build_filename(g_get_user_data_dir(), "surf", "cef",
		    "Default", "Extensions", path, NULL);
	g_free(path);
	return dir;
}

static int
ispinned(cef_list_value_t *list, const cef_string_t *id)
{
	cef_string_userfree_t item;
	size_t i;
	int same;

	for (i = 0; i < list->get_size(list); i++) {
		if (!(item = list->get_string(list, i)))
			continue;
		same = !cef_string_utf16_cmp(item, id);
		cef_string_userfree_free(item);
		if (same)
			return 1;
	}
	return 0;
}

static void
removebutton(void *button)
{
	if (!button)
		return;
	if (button == nextbutton)
		nextbutton = NULL;
	if (button == anchor) {
		hidepanel();
		anchor = NULL;
	}
	gtk_widget_destroy(button);
}

/* Keep an ID even when disabled or unpinned so only new installs get
 * pinned. Reuse the widget while its version directory is unchanged. */
static int
storebuttons(cef_dictionary_value_t *settings, cef_list_value_t *list)
{
	cef_dictionary_value_t *ext;
	cef_string_t id = { 0 };
	cef_string_list_t keys;
	GHashTable *buttons;
	GtkWidget *button;
	char *name, *path;
	void *old;
	size_t i, n;
	int changed = 0, disabled;

	buttons = g_hash_table_new_full(g_str_hash, g_str_equal, g_free,
	    removebutton);
	keys = cef_string_list_alloc();
	settings->get_keys(settings, keys);
	n = cef_string_list_size(keys);
	for (i = 0; i < n; i++) {
		cef_string_list_value(keys, i, &id);
		ext = settings->get_dictionary(settings, &id);
		name = utf8(&id);
		path = ext ? storepath(ext, name, &disabled) : NULL;
		if (ext)
			DROP(ext);
		if (!path) {
			cef_string_clear(&id);
			g_free(name);
			continue;
		}
		if (disabled) {
			g_clear_pointer(&path, g_free);
		} else if (!ispinned(list, &id)) {
			if (installed && !g_hash_table_contains(installed, name)
			    && list->set_string(list, list->get_size(list), &id))
				changed = 1;
			else
				g_clear_pointer(&path, g_free);
		}
		cef_string_clear(&id);
		button = installed ? g_hash_table_lookup(installed, name) : NULL;
		if (path && button && !strcmp(path,
		    g_object_get_data(G_OBJECT(button), "store"))) {
			g_hash_table_steal_extended(installed, name, &old, NULL);
			g_free(old);
		} else {
			button = path ? addbutton(path, name) : NULL;
		}
		g_hash_table_insert(buttons, name, button);
		g_free(path);
	}
	cef_string_list_free(keys);
	if (installed)
		g_hash_table_unref(installed);
	installed = buttons;
	return changed;
}

static gboolean
syncbuttons(void *data)
{
	cef_preference_manager_t *prefs = data;
	cef_dictionary_value_t *settings;
	cef_string_t key, pin, error = { 0 };
	cef_value_t *state, *value;
	cef_list_value_t *list;

	addonidle = 0;
	if (quitting)
		return G_SOURCE_REMOVE;
	key = utf16("extensions.settings");
	pin = utf16("extensions.pinned_extensions");
	state = prefs->get_preference(prefs, &key);
	value = prefs->get_preference(prefs, &pin);
	settings = state ? state->get_dictionary(state) : NULL;
	list = value ? value->get_list(value) : NULL;
	if (settings && list && storebuttons(settings, list)) {
		if (!prefs->set_preference(prefs, &pin, value, &error))
			warnx("cannot pin Chromium extension");
		cef_string_clear(&error);
		value = NULL;
	}
	if (settings)
		DROP(settings);
	if (list)
		DROP(list);
	if (value)
		DROP(value);
	if (state)
		DROP(state);
	cef_string_clear(&pin);
	cef_string_clear(&key);
	return G_SOURCE_REMOVE;
}

static void
addonchanged(cef_preference_observer_t *self, const cef_string_t *key)
{
	if (!addonidle && !quitting)
		addonidle = g_idle_add(syncbuttons, addonprefs);
}

static void
addbuttons(void)
{
	static cef_preference_observer_t changes = {
		.base = BASE(cef_preference_observer_t),
		.on_preference_changed = addonchanged
	};
	cef_request_context_t *ctx;
	cef_string_t key;
	char **paths, **p;

	if (private)
		return;
	if (addonpaths) {
		paths = g_strsplit(addonpaths, ",", -1);
		for (p = paths; *p; p++)
			addbutton(*p, NULL);
		g_strfreev(paths);
	}
	ctx = cef_request_context_get_global_context();
	addonprefs = &ctx->base;
	key = utf16("extensions.settings");
	installs = addonprefs->add_preference_observer(addonprefs, &key,
	    &changes);
	cef_string_clear(&key);
	key = utf16("extensions.pinned_extensions");
	pins = addonprefs->add_preference_observer(addonprefs, &key, &changes);
	cef_string_clear(&key);
	syncbuttons(addonprefs);
}

static void
stopbuttons(void)
{
	if (installs)
		DROP(installs);
	if (pins)
		DROP(pins);
	if (addonidle)
		g_source_remove(addonidle);
	if (installed)
		g_hash_table_unref(installed);
	if (addonprefs)
		DROP(addonprefs);
}

/* Coordinates are relative to a single 26-pixel tab cell. */

static const char *
stripcolor(void)
{
	return private ? "#141414" : dark ? "#1f1f23" : "#e4e4e5";
}

static void
paint(cairo_t *cr, const char *hex)
{
	GdkRGBA color;

	gdk_rgba_parse(&color, hex);
	gdk_cairo_set_source_rgba(cr, &color);
}

static void
tile(cairo_t *cr, int w, int h, int pin)
{
	double r = 6, a = pin ? 2.5 : 2, b, c;

	b = w - a;
	c = h - a;
	cairo_new_sub_path(cr);
	cairo_arc(cr, b - r, a + r, r, -G_PI_2, 0);
	cairo_arc(cr, b - r, c - r, r, 0, G_PI_2);
	cairo_arc(cr, a + r, c - r, r, G_PI_2, G_PI);
	cairo_arc(cr, a + r, a + r, r, G_PI, 3 * G_PI_2);
	cairo_close_path(cr);
}

static void
tabtext(GtkWidget *widget, cairo_t *cr, const char *text, const char *hex,
    const char *bg, int left, int right, int h)
{
	PangoFontDescription *font;
	PangoLayout *layout;
	cairo_pattern_t *fade = NULL;
	GdkRGBA ink;
	int width, height;

	if (right <= left)
		return;
	layout = gtk_widget_create_pango_layout(widget, text);
	font = pango_font_description_from_string("Libertinus Sans 13px");
	pango_layout_set_font_description(layout, font);
	pango_font_description_free(font);
	pango_layout_set_single_paragraph_mode(layout, TRUE);
	pango_layout_get_pixel_size(layout, &width, &height);
	cairo_save(cr);
	cairo_rectangle(cr, left, 0, right - left, h);
	cairo_clip(cr);
	paint(cr, hex);
	cairo_move_to(cr, left, (h - height) / 2);
	pango_cairo_show_layout(cr, layout);
	if (width > right - left) {
		gdk_rgba_parse(&ink, bg);
		fade = cairo_pattern_create_linear(MAX(left, right - 14), 0,
		    right, 0);
		cairo_pattern_add_color_stop_rgba(fade, 0, ink.red, ink.green,
		    ink.blue, 0);
		cairo_pattern_add_color_stop_rgb(fade, 1, ink.red, ink.green,
		    ink.blue);
		cairo_set_source(cr, fade);
		cairo_rectangle(cr, right - 14, 0, 14, h);
		cairo_fill(cr);
		cairo_pattern_destroy(fade);
	}
	cairo_restore(cr);
	g_object_unref(layout);
}

static gboolean
drawtab(GtkWidget *widget, cairo_t *cr, void *data)
{
	Tab *t = data, *next;
	GList *pos;
	const char *selected, *hover, *line, *ink, *name, *bg;
	int w, h, x, y, active, hot;

	w = gtk_widget_get_allocated_width(widget);
	h = gtk_widget_get_allocated_height(widget);
	active = t == cur;
	hot = t->hover || active;
	pos = g_list_find(pages, t);
	next = pos && pos->next ? pos->next->data : NULL;
	line = dark ? "#505053" : "#c9c9ca";
	hover = dark ? "#313135" : "#f2f2f3";
	selected = private ? (proxied ? "#2b1f38" : "#262626") :
	    dark ? "#39393b" : "#ffffff";
	ink = hot ? (dark ? "#f1f1f1" : "#3c4043") :
	    dark ? "#bbbbbc" : "#6e7074";

	bg = active ? selected : t->hover ? hover : stripcolor();
	paint(cr, stripcolor());
	cairo_paint(cr);
	if (t->pinned || hot) {
		tile(cr, w, h, t->pinned);
		paint(cr, bg);
		cairo_fill_preserve(cr);
		if (t->pinned) {
			paint(cr, line);
			cairo_set_line_width(cr, 1);
			cairo_stroke(cr);
		} else {
			cairo_new_path(cr);
		}
	} else if (!next || (next != cur && !next->hover)) {
		paint(cr, dark ? "#454549" : "#d0d0d1");
		cairo_rectangle(cr, w - 1, (h - 12) / 2, 1, 12);
		cairo_fill(cr);
	}
	x = t->pinned ? (w - ICON) / 2 : 10;
	y = (h - ICON) / 2;
	if (t->icon && t->tone == (dark ? -1 : 1)) {
		cairo_surface_t *mask;

		mask = gdk_cairo_surface_create_from_pixbuf(t->icon, 1, NULL);
		paint(cr, dark ? "#e5e5e7" : "#24292f");
		cairo_mask_surface(cr, mask, x, y);
		cairo_surface_destroy(mask);
	} else if (t->icon) {
		gdk_cairo_set_source_pixbuf(cr, t->icon, x, y);
		cairo_rectangle(cr, x, y, ICON, ICON);
		cairo_fill(cr);
	} else {
		paint(cr, dark ? "#9aa0a6" : "#85898e");
		cairo_set_line_width(cr, 1.2);
		cairo_arc(cr, x + 8, y + 8, 6, 0, 2 * G_PI);
		cairo_move_to(cr, x + 2, y + 8);
		cairo_line_to(cr, x + 14, y + 8);
		cairo_stroke(cr);
		cairo_save(cr);
		cairo_translate(cr, x + 8, y + 8);
		cairo_scale(cr, .46, 1);
		cairo_arc(cr, 0, 0, 6, 0, 2 * G_PI);
		cairo_restore(cr);
		cairo_stroke(cr);
	}
	if (t->pinned)
		return FALSE;
	name = *t->title ? t->title : t->url;
	if (!strcmp(name, "about:blank"))
		name = "New tab";
	tabtext(widget, cr, name, ink, bg, 32, w - (hot ? 28 : 10), h);
	if (hot) {
		x = w - 16;
		y = h / 2;
		if (t->hoverclose) {
			paint(cr, dark ? "#525256" : "#dcdcdd");
			cairo_arc(cr, x, y, 8, 0, 2 * G_PI);
			cairo_fill(cr);
		}
		paint(cr, dark ? "#e7e7e8" : "#464649");
		cairo_set_line_cap(cr, CAIRO_LINE_CAP_ROUND);
		cairo_set_line_width(cr, 1.45);
		cairo_move_to(cr, x - 3, y - 3);
		cairo_line_to(cr, x + 3, y + 3);
		cairo_move_to(cr, x - 3, y + 3);
		cairo_line_to(cr, x + 3, y - 3);
		cairo_stroke(cr);
	}
	return FALSE;
}

static int
pincount(void)
{
	GList *p;
	int n = 0;

	for (p = pages; p; p = p->next)
		if (((Tab *)p->data)->pinned)
			n++;
	return n;
}

static void
movetab(Tab *t, int pos)
{
	int pins, total;

	pins = pincount();
	total = g_list_length(pages);
	pos = t->pinned ? CLAMP(pos, 0, pins - 1) : CLAMP(pos, pins, total - 1);
	if (g_list_index(pages, t) == pos)
		return;
	pages = g_list_remove(pages, t);
	pages = g_list_insert(pages, t, pos);
	gtk_box_reorder_child(GTK_BOX(pagesbox), t->button, pos);
	gtk_widget_queue_draw(pagesbox);
}

static void
enddrag(void)
{
	if (dragtimer)
		g_source_remove(dragtimer);
	dragtimer = 0;
	dragtab = NULL;
}

/* Keep the grab point relative to the viewport as the button moves. */
static void
dragmove(void)
{
	GtkAdjustment *adj;
	int width, x, first;

	adj = gtk_scrolled_window_get_hadjustment(GTK_SCROLLED_WINDOW(strip));
	width = gtk_widget_get_allocated_width(dragtab->button);
	first = dragtab->pinned ? 0 : pincount();
	x = dragx + gtk_adjustment_get_value(adj) - dragoffset - first * ROW;
	movetab(dragtab, first + (int)floor((double)x / width + .5));
}

static gboolean
dragscroll(void *data)
{
	GtkAdjustment *adj;
	int offset, visible, limit, step = 0;

	if (!dragtab || dragtab->closing || !showtabs) {
		dragtimer = 0;
		dragtab = NULL;
		return G_SOURCE_REMOVE;
	}
	adj = gtk_scrolled_window_get_hadjustment(GTK_SCROLLED_WINDOW(strip));
	visible = gtk_adjustment_get_page_size(adj);
	offset = gtk_adjustment_get_value(adj);
	limit = dragtab->pinned ? pincount() * ROW :
	    gtk_adjustment_get_upper(adj);
	if (dragx <= 12 && offset > 0)
		step = -MIN(ROW, offset);
	else if (dragx >= visible - 12 && offset + visible < limit)
		step = MIN(ROW, limit - offset - visible);
	if (step) {
		gtk_adjustment_set_value(adj, offset + step);
		dragmove();
	}
	return G_SOURCE_CONTINUE;
}

static void
reveal(GtkWidget *widget, GtkAllocation *rect, void *data)
{
	GtkAdjustment *adj;
	GtkAllocation bounds;

	if (!cur || !cur->button || !showtabs || dragtimer)
		return;
	adj = gtk_scrolled_window_get_hadjustment(GTK_SCROLLED_WINDOW(strip));
	gtk_widget_get_allocation(cur->button, &bounds);
	gtk_adjustment_clamp_page(adj, bounds.x, bounds.x + bounds.width);
}

static Tab *
tabat(int x, int y, int *left)
{
	GtkAllocation rect;
	GList *p;
	Tab *t, *hit = NULL;
	int over, close;

	for (p = pages; p; p = p->next) {
		t = p->data;
		gtk_widget_get_allocation(t->button, &rect);
		over = y >= 0 && y < rect.height && x >= rect.x &&
		    x < rect.x + rect.width;
		close = over && !t->pinned && abs(x - rect.x - rect.width +
		    16) <= 8 && abs(y - ROW / 2) <= 8;
		if (over) {
			hit = t;
			*left = rect.x;
		}
		if (t->hover != over || t->hoverclose != close) {
			t->hover = over;
			t->hoverclose = close;
			gtk_widget_queue_draw(pagesbox);
		}
	}
	return hit;
}

static gboolean
tabevent(GtkWidget *widget, GdkEvent *ev, void *data)
{
	GtkAdjustment *adj;
	Tab *t;
	double x, y;
	int left = 0;

	if (ev->type == GDK_GRAB_BROKEN || (ev->type == GDK_MOTION_NOTIFY &&
	    !(ev->motion.state & GDK_BUTTON1_MASK)))
		enddrag();
	if (!gdk_event_get_coords(ev, &x, &y))
		return FALSE;
	if (dragtab && (ev->type == GDK_MOTION_NOTIFY ||
	    (ev->type == GDK_BUTTON_RELEASE && ev->button.button == 1))) {
		if (dragtimer || gtk_drag_check_threshold(widget, dragstart, 0,
		    x, 0)) {
			dragx = x;
			if (!dragtimer && ev->type == GDK_MOTION_NOTIFY)
				dragtimer = g_timeout_add(60, dragscroll, NULL);
			dragmove();
		}
		if (ev->type == GDK_BUTTON_RELEASE) {
			enddrag();
			reveal(NULL, NULL, NULL);
		}
		return TRUE;
	}
	if (ev->type != GDK_BUTTON_PRESS && ev->type != GDK_ENTER_NOTIFY &&
	    ev->type != GDK_LEAVE_NOTIFY && ev->type != GDK_MOTION_NOTIFY)
		return FALSE;
	adj = gtk_scrolled_window_get_hadjustment(GTK_SCROLLED_WINDOW(strip));
	t = tabat(x + gtk_adjustment_get_value(adj),
	    ev->type == GDK_LEAVE_NOTIFY ? -1 : y, &left);
	if (!t || ev->type != GDK_BUTTON_PRESS)
		return FALSE;
	hidepanel();
	if (!t->pinned && (ev->button.button == 2 ||
	    (ev->button.button == 1 && t->hoverclose))) {
		if (pages->next)
			closetab(t);
		else
			closeall();
	} else if (ev->button.button == 1 && !t->closing) {
		dragstart = x;
		dragoffset = x + gtk_adjustment_get_value(adj) - left;
		selecttab(t);
		dragtab = t;
	}
	return TRUE;
}

static void
addtab(Tab *t)
{
	t->button = gtk_drawing_area_new();
	gtk_box_pack_start(GTK_BOX(pagesbox), t->button, FALSE, FALSE, 0);
	g_signal_connect(t->button, "draw", G_CALLBACK(drawtab), t);
	gtk_widget_show(t->button);
}

static gboolean
tablabels(void *data)
{
	Tab *t;
	GList *p;
	int width, pins, normal;

	pins = pincount();
	normal = g_list_length(pages) - pins;
	width = gtk_widget_get_allocated_width(strip) - pins * ROW;
	width = CLAMP(width / MAX(1, normal), MINWIDTH, MAXWIDTH);
	for (p = pages; p; p = p->next) {
		t = p->data;
		gtk_widget_set_size_request(t->button, t->pinned ? ROW : width,
		    ROW);
		gtk_widget_queue_draw(t->button);
	}
	reveal(NULL, NULL, NULL);
	return G_SOURCE_REMOVE;
}

static void
stripresize(GtkWidget *widget, GtkAllocation *rect, void *data)
{
	static int width;

	if (width != rect->width) {
		width = rect->width;
		g_idle_add(tablabels, NULL);
	}
}

static void
topbar(GtkWidget *box)
{
	GtkWidget *events;

	tabs = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 0);
	gtk_box_pack_start(GTK_BOX(box), tabs, FALSE, FALSE, 0);
	/* Keep one input window above the scrolling, moving tab cells. */
	events = gtk_event_box_new();
	gtk_event_box_set_above_child(GTK_EVENT_BOX(events), TRUE);
	gtk_widget_add_events(events, GDK_BUTTON_PRESS_MASK |
	    GDK_BUTTON_RELEASE_MASK | GDK_ENTER_NOTIFY_MASK |
	    GDK_LEAVE_NOTIFY_MASK | GDK_POINTER_MOTION_MASK);
	g_signal_connect(events, "event", G_CALLBACK(tabevent), NULL);
	gtk_box_pack_start(GTK_BOX(tabs), events, TRUE, TRUE, 0);
	strip = gtk_scrolled_window_new(NULL, NULL);
	gtk_scrolled_window_set_policy(GTK_SCROLLED_WINDOW(strip),
	    GTK_POLICY_EXTERNAL, GTK_POLICY_NEVER);
	gtk_container_add(GTK_CONTAINER(events), strip);
	pagesbox = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 0);
	gtk_container_add(GTK_CONTAINER(strip), pagesbox);
	g_signal_connect(strip, "size-allocate", G_CALLBACK(stripresize), NULL);
	g_signal_connect(pagesbox, "size-allocate", G_CALLBACK(reveal), NULL);
	addbuttons();
	gtk_widget_show_all(tabs);
	gtk_widget_set_visible(tabs, showtabs);
}

static void
refresh(void)
{
	char *title;

	if (!cur)
		return;
	title = g_strdup_printf("%s%s%s - surf", modes[private],
	    private ? " " : "", *cur->title ? cur->title : cur->url);
	gtk_window_set_title(GTK_WINDOW(win), title);
	g_free(title);
	XChangeProperty(display, xid, uri, XA_STRING, 8, PropModeReplace,
	    (unsigned char *)cur->url, strlen(cur->url));
	if (!timeout) {
		gtk_widget_set_name(status, insert ? "insert" :
		    passthrough ? "pass" : "status");
		title = g_strdup_printf("%s%s%s", modes[private],
		    private ? "  " : "", passthrough ? "PASSTHROUGH" :
		    insert ? "INSERT" : cur->url);
		gtk_label_set_text(GTK_LABEL(status), title);
		g_free(title);
		gtk_widget_set_visible(status, (showstatus || insert || passthrough) &&
		    !gtk_widget_get_visible(entry));
	}
	if (showtabs)
		tablabels(NULL);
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
	gtk_widget_set_name(status, "message");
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
	t->serial++;
	g_clear_object(&t->icon);
	if (t == cur) {
		hidepanel();
		generation++;
		insert = hinting = count = 0;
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
	if (cur->window)
		cur->window->activate(cur->window);
}

static void
selecttab(Tab *t)
{
	if (!t || t->closing)
		return;
	enddrag();
	hidepanel();
	if (cur && cur != t && !cur->closing) {
		cur->host->set_focus(cur->host, 0);
		if (cur->window)
			cur->window->hide(cur->window);
	}
	if (cur && cur != t && !cur->closing)
		previous = cur;
	generation++;
	cur = t;
	chord[0] = count = passthrough = insert = hinting = 0;
	gtk_stack_set_visible_child(GTK_STACK(stack), t->view);
	if (t->window) {
		XSync(display, False);
		t->window->show(t->window);
	}
	refresh();
	focus();
}

static void
newtab(const char *url, int background)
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
	info.runtime_style = private ? CEF_RUNTIME_STYLE_ALLOY :
	    CEF_RUNTIME_STYLE_CHROME;
	info.parent_window = GDK_WINDOW_XID(gtk_widget_get_window(t->view));
	info.bounds.width = gtk_widget_get_allocated_width(stack);
	info.bounds.height = gtk_widget_get_allocated_height(stack);
	settings.size = sizeof(settings);
	settings.javascript = nojs ? STATE_DISABLED : STATE_DEFAULT;
	if (private) {
		settings.webgl = STATE_DISABLED;
		settings.javascript_access_clipboard = STATE_DISABLED;
		if (proxied)
			settings.remote_fonts = STATE_DISABLED;
	}
	settings.image_loading = noimages ? STATE_DISABLED : STATE_DEFAULT;
	addr = utf16(url);
	XSync(display, False);
	t->browser = cef_browser_host_create_browser_sync(&info, &client,
	    &addr, &settings, NULL, NULL);
	cef_string_clear(&addr);
	if (!t->browser)
		errx(1, "cannot create CEF browser");
	t->host = t->browser->get_host(t->browser);
	if (!private) {
		cef_browser_view_t *bv;

		t->browser->base.add_ref(&t->browser->base);
		bv = cef_browser_view_get_for_browser(t->browser);
		if (bv) {
			t->window = bv->base.get_window(&bv->base);
			DROP(&bv->base);
		}
	}
	documentstart(t);
	media(t);
	if (forced)
		emulate(t, "Emulation.setAutoDarkModeOverride",
		    "{\"enabled\":true}");
	if (initialzoom)
		t->host->set_zoom_level(t->host, initialzoom);
	XSync(cef_get_xdisplay(), False);
	t->url = g_strdup(url);
	t->title = g_strdup("");
	pages = g_list_append(pages, t);
	addtab(t);
	g_signal_connect(t->view, "size-allocate", G_CALLBACK(resize), t);
	if (background && cur) {
		if (t->window)
			t->window->hide(t->window);
		refresh();
		focus();
	} else {
		selecttab(t);
	}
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

	if (panelbrowser && browser->get_identifier(browser) ==
	    panelbrowser->get_identifier(panelbrowser)) {
		DROP(browser);
		panelclosed();
		return;
	}
	t = lookup(browser);
	DROP(browser);
	if (!t)
		return;
	if (t == dragtab)
		enddrag();
	p = g_list_find(pages, t);
	next = p->next ? p->next->data : p->prev ? p->prev->data : NULL;
	pages = g_list_delete_link(pages, p);
	if (previous == t)
		previous = NULL;
	if (cur == t) {
		cur = NULL;
		selecttab(next);
	}
	g_clear_object(&t->icon);
	gtk_widget_destroy(t->button);
	gtk_widget_destroy(t->view);
	if (t->registration)
		DROP(t->registration);
	if (t->window)
		DROP(&t->window->base.base);
	DROP(t->host);
	DROP(t->browser);
	g_free(lastclosed);
	lastclosed = t->url;
	g_free(t->title);
	g_free(t);
	if (!pages) {
		if (panelhost)
			hidepanel();
		if (!panelhost && !auxwindows)
			cef_quit_message_loop();
	} else {
		refresh();
	}
}

static void
tabpos(const char *arg, int move)
{
	Tab *target;
	GList *p;
	char *end;
	int first, last, total, pos;
	gint64 n;

	total = g_list_length(pages);
	pos = g_list_index(pages, cur);
	first = move && !cur->pinned ? pincount() : 0;
	last = move && cur->pinned ? pincount() - 1 : total - 1;
	if (!move && !strcmp(arg, "last")) {
		selecttab(previous);
		return;
	}
	if (!strcmp(arg, "+") || (!*arg && !move)) {
		n = pos == last ? first : pos + 1;
	} else if (!strcmp(arg, "-")) {
		n = pos == first ? last : pos - 1;
	} else if (!*arg || !strcmp(arg, "start")) {
		n = 0;
	} else if (!strcmp(arg, "end")) {
		n = total - 1;
	} else {
		n = g_ascii_strtoll(arg, &end, 10);
		if (*end || !n) {
			for (p = pages; p && !move; p = p->next) {
				target = p->data;
				if (g_str_match_string(arg, target->title, TRUE)
				    || g_str_match_string(arg, target->url, TRUE)) {
					selecttab(target);
					return;
				}
			}
			message("No matching tab");
			return;
		}
		n = n < 0 ? n + total : n - 1;
	}
	if (n < 0 || n >= total) {
		message("No such tab");
	} else if (move) {
		enddrag();
		movetab(cur, n);
		refresh();
	} else {
		target = g_list_nth_data(pages, n);
		selecttab(target == cur && previous ? previous : target);
	}
}

static void
onlytab(void)
{
	GList *p, *next;

	for (p = pages; p; p = next) {
		next = p->next;
		if (p->data != cur && !((Tab *)p->data)->pinned)
			closetab(p->data);
	}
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

typedef struct {
	char *text;
	char *name;
	char *url;
} Choice;

static GArray *choices;
static int quick, first;
static char *prefix, *filter;

static void
freechoice(void *data)
{
	Choice *item = data;

	g_free(item->text);
	g_free(item->name);
	g_free(item->url);
}

static void
offer(const char *name, const char *url)
{
	Choice item;

	item.text = g_strconcat(prefix, quick ? name : url, NULL);
	item.name = g_strdup(name);
	item.url = g_strdup(url);
	g_array_append_val(choices, item);
	nchoices++;
}

static void
paintmatch(GtkWidget *widget, const char *text)
{
	char *html, *before, *match, *after;
	const char *p;
	size_t len;

	len = filter ? strlen(filter) : 0;
	if (len) {
		for (p = text; *p; p = g_utf8_next_char(p))
			if (!g_ascii_strncasecmp(p, filter, len))
				break;
		if (*p) {
			before = g_markup_escape_text(text, p - text);
			match = g_markup_escape_text(p, len);
			after = g_markup_escape_text(p + len, -1);
			html = g_strdup_printf("%s<span foreground='%s'>"
			    "%s</span>%s", before, private ? "#7fb07f" : dark ? "#91c8ff" : "#075eb5",
			    match, after);
			gtk_label_set_markup(GTK_LABEL(widget), html);
			g_free(html);
			g_free(before);
			g_free(match);
			g_free(after);
			return;
		}
	}
	gtk_label_set_text(GTK_LABEL(widget), text);
}

static void
paintmenu(void)
{
	Choice *c;
	int i, n, visible;

	if (!choices)
		return;
	visible = CLAMP(gtk_widget_get_allocated_height(win) / 42 - 1,
	    3, (int)G_N_ELEMENTS(rows));
	if (selected < first)
		first = MAX(0, selected);
	if (selected >= first + visible)
		first = selected - visible + 1;
	for (i = 0; i < (int)G_N_ELEMENTS(rows); i++) {
		n = i + first;
		if (i >= visible || n >= nchoices) {
			gtk_widget_hide(rows[i]);
			continue;
		}
		c = &g_array_index(choices, Choice, n);
		paintmatch(names[i], c->name);
		paintmatch(urls[i], c->url);
		gtk_widget_set_name(rows[i], selected == n ? "sel" :
		    n % 2 ? "even" : "odd");
		gtk_widget_show_all(rows[i]);
	}
	if (nchoices) {
		gtk_widget_set_size_request(menu, -1,
		    gtk_widget_get_allocated_height(win) / 2 - 20);
		gtk_widget_show(heading);
	}
	gtk_widget_set_visible(menu, nchoices > 0 && gtk_widget_get_visible(entry));
}

/* Open qutebrowser's index read-only. It remains the owner of its history. */
static void
qhistory(const char *query)
{
	sqlite3_stmt *stmt;
	sqlite3 *db;
	const char *url, *title;
	char *path;
	int i;

	path = g_build_filename(g_get_user_data_dir(), "qutebrowser",
	    "history.sqlite", NULL);
	if (!g_file_test(path, G_FILE_TEST_IS_REGULAR)) {
		g_free(path);
		return;
	}
	if (sqlite3_open_v2(path, &db, SQLITE_OPEN_READONLY, NULL) != SQLITE_OK)
		goto done;
	if (sqlite3_prepare_v2(db, "SELECT url,title FROM CompletionHistory "
	    "WHERE (url LIKE 'https://%' OR url LIKE 'http://%') AND "
	    "(instr(lower(url),lower(?1)) OR instr(lower(title),lower(?1))) "
	    "ORDER BY last_atime DESC LIMIT 40", -1, &stmt, NULL) != SQLITE_OK)
		goto done;
	sqlite3_bind_text(stmt, 1, query, -1, SQLITE_STATIC);
	while (sqlite3_step(stmt) == SQLITE_ROW) {
		url = (const char *)sqlite3_column_text(stmt, 0);
		title = (const char *)sqlite3_column_text(stmt, 1);
		if (!url || !title || !g_utf8_validate(url, -1, NULL) ||
		    !g_utf8_validate(title, -1, NULL) || strpbrk(url, "\r\n"))
			continue;
		for (i = 0; i < nchoices; i++)
			if (!strcmp(g_array_index(choices, Choice, i).url, url))
				break;
		if (i == nchoices)
			offer(*title ? title : url, url);
	}
	sqlite3_finalize(stmt);
done:
	sqlite3_close(db);
	g_free(path);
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

	if (private)
		return;
	qhistory(filter);
	if (!(fp = fopen(historyfile, "r")))
		return;
	if (fseek(fp, -65536L, SEEK_END) < 0)
		rewind(fp);
	buf = g_malloc(65537);
	n = fread(buf, 1, 65536, fp);
	fclose(fp);
	buf[n] = '\0';
	lines = g_strsplit(buf, "\n", -1);
	for (i = (int)g_strv_length(lines) - 1; i >= 0; i--) {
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
			if (!strcmp(g_array_index(choices, Choice, j).url, url))
				break;
		if (j == nchoices)
			offer(title && *title ? title : url, url);
	}
	g_strfreev(lines);
	g_free(buf);
}

static void
tablist(const char *filter)
{
	GList *p;
	Tab *t;
	char index[16];
	int i;

	for (p = pages, i = 1; p; p = p->next, i++) {
		t = p->data;
		g_snprintf(index, sizeof(index), "%d", i);
		if (!*filter || g_str_has_prefix(index, filter) ||
		    g_str_match_string(filter, t->title, TRUE) ||
		    g_str_match_string(filter, t->url, TRUE))
			offer(index, *t->title ? t->title : t->url);
	}
}

static void
suggest(const char *text)
{
	static const Key verbs[] = {
		{ "open", "Open a URL or search" },
		{ "quickmark-load", "Open a quickmark" },
		{ "quickmark-save", "Save this page as a quickmark" },
		{ "quickmark-del", "Remove a Surf quickmark" },
		{ "bookmark-load", "Open a bookmark" },
		{ "bookmark-add", "Bookmark this page" },
		{ "history", "Browse history" },
		{ "tab-focus", "Switch tabs" },
		{ "tab-move", "Move a tab" },
		{ "incog", "Open a private window" },
		{ "tor", "Open a Tor window" },
		{ "i2p", "Open an I2P window" },
		{ "js", "Toggle JavaScript for this site" },
		{ "darkmode", "Toggle forced dark mode" },
		{ "images", "Toggle images on this site" },
		{ "readability", "Toggle reader mode" },
		{ "mpv", "Play the page in mpv" },
		{ "feeds", "Open feeds from this page" },
		{ "rss", "Open RSS" },
		{ "zotero", "Send this page to Zotero" },
		{ "json", "Format JSON" },
		{ "ext list", "List extensions" },
		{ "ext add", "Register an unpacked extension" },
		{ "ext enable", "Enable an extension at next launch" },
		{ "ext disable", "Disable an extension at next launch" },
		{ "ext remove", "Forget an extension" },
		{ "session-save", "Save this session" },
		{ "session-load", "Open saved tabs" },
		{ "restart", "Restart Surf and restore tabs" },
		{ "quit", "Close Surf" }
	};
	size_t i;

	prefix = ":";
	quick = 1;
	gtk_label_set_text(GTK_LABEL(heading), "Commands");
	for (i = 0; i < G_N_ELEMENTS(verbs); i++)
		if (g_str_has_prefix(verbs[i].key, text))
			offer(verbs[i].key, verbs[i].cmd);
}

static void
changed(GtkEntry *e, void *data)
{
	const char *s, *arg;

	if (cycling)
		return;
	g_array_set_size(choices, 0);
	g_clear_pointer(&filter, g_free);
	first = 0;
	nchoices = 0;
	selected = -1;
	s = gtk_entry_get_text(e);
	quick = g_str_has_prefix(s, ":quickmark-load ") ||
	    g_str_has_prefix(s, ":quickmark-del ");
	gtk_label_set_text(GTK_LABEL(heading), quick ? "Quickmarks" :
	    g_str_has_prefix(s, ":tab-") ? "Tabs" :
	    g_str_has_prefix(s, ":bookmark-") ? "Bookmarks" :
	    g_str_has_prefix(s, ":history") ? "History" : "Open");
	if (g_str_has_prefix(s, ":tab-select ") ||
	    g_str_has_prefix(s, ":tab-focus ")) {
		quick = 1;
		prefix = ":tab-focus ";
		tablist(strchr(s, ' ') + 1);
	} else if (g_str_has_prefix(s, ":history ")) {
		prefix = ":open ";
		recent(strchr(s, ' ') + 1);
	} else if (quick || g_str_has_prefix(s, ":open ") ||
	    g_str_has_prefix(s, ":bookmark-load ")) {
		arg = strchr(s, ' ') + 1;
		if (g_str_has_prefix(arg, "-t ") || g_str_has_prefix(arg, "-b "))
			arg += 3;
		prefix = g_strndup(s, arg - s);
		if (!private && (quick || g_str_has_prefix(s, ":open ")))
			marklist(arg, offer);
		if (!private && !quick)
			bookmarklist(arg, offer);
		if (g_str_has_prefix(s, ":open "))
			recent(arg);
		g_free(prefix);
	} else if (*s == ':' && (!strchr(s, ' ') ||
	    g_str_has_prefix(s, ":ext "))) {
		suggest(s + 1);
	} else if ((*s == '/' || *s == '?') && cur) {
		find(s + 1, *s == '/', 0);
	}
	arg = strchr(s, ' ');
	if (!arg && *s == ':')
		filter = g_strdup(s + 1);
	if (arg) {
		arg++;
		if (g_str_has_prefix(arg, "-t ") || g_str_has_prefix(arg, "-b "))
			arg += 3;
		filter = g_strdup(arg);
	}
	paintmenu();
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

static char *cmdfile, *draft, *killbuf;
static GQueue commands = G_QUEUE_INIT;
static GList *cursor;

static void
remember(const char *s)
{
	char *line;

	if (private || g_str_has_prefix(s, ":tor") ||
	    g_str_has_prefix(s, ":i2p") || g_str_has_prefix(s, ":incog") ||
	    g_str_has_prefix(s, ":open -p") || g_str_has_prefix(s, ":o -p"))
		return;
	if (!s[0] || !s[1] || !strchr(":/?", *s) ||
	    strpbrk(s, "\r\n") || !g_strcmp0(commands.tail ?
	    commands.tail->data : NULL, s))
		return;
	if (commands.length == 100)
		g_free(g_queue_pop_head(&commands));
	line = g_strdup(s);
	g_queue_push_tail(&commands, line);
}

static void
commandfile(int save)
{
	GString *out;
	GList *p;
	char **lines, *buf;
	int i;

	if (private)
		return;
	if (save) {
		out = g_string_new(NULL);
		for (p = commands.head; p; p = p->next)
			g_string_append_printf(out, "%s\n", (char *)p->data);
		g_file_set_contents_full(cmdfile, out->str, out->len,
		    G_FILE_SET_CONTENTS_CONSISTENT, 0600, NULL);
		g_string_free(out, TRUE);
	} else if (g_file_get_contents(cmdfile, &buf, NULL, NULL)) {
		lines = g_strsplit(buf, "\n", -1);
		for (i = 0; lines[i]; i++)
			if (g_utf8_validate(lines[i], -1, NULL))
				remember(lines[i]);
		g_strfreev(lines);
		g_free(buf);
	}
}

static void
recall(int prev)
{
	GList *p;
	const char *s;

	if (!cursor) {
		if (!prev)
			return;
		g_free(draft);
		draft = g_strdup(gtk_entry_get_text(GTK_ENTRY(entry)));
	}
	for (p = !cursor ? commands.tail : prev ? cursor->prev : cursor->next;
	    p; p = prev ? p->prev : p->next) {
		s = p->data;
		if (g_str_has_prefix(s, draft))
			break;
	}
	if (prev && !p)
		return;
	cursor = p;
	gtk_entry_set_text(GTK_ENTRY(entry), p ? p->data : draft);
	gtk_editable_set_position(GTK_EDITABLE(entry), -1);
}

static int
linekey(GdkEventKey *ev)
{
	GtkEditable *edit;
	GtkMovementStep step;
	const char *s, *p;
	int key, pos, end, start, ctrl, alt, shift;

	ctrl = ev->state & GDK_CONTROL_MASK;
	shift = ev->state & GDK_SHIFT_MASK;
	alt = ev->state & GDK_MOD1_MASK;
	key = gdk_keyval_to_lower(ev->keyval);
	if (!ctrl && !alt)
		return 0;
	edit = GTK_EDITABLE(entry);
	s = gtk_entry_get_text(GTK_ENTRY(entry));
	pos = gtk_editable_get_position(edit);
	end = gtk_entry_get_text_length(GTK_ENTRY(entry));
	start = *s && strchr(":/?", *s) ? 1 : 0;
	if (ctrl && (key == GDK_KEY_p || key == GDK_KEY_n)) {
		recall(key == GDK_KEY_p);
	} else if (ctrl && (key == GDK_KEY_a || key == GDK_KEY_e)) {
		gtk_editable_set_position(edit, key == GDK_KEY_a ? start : end);
	} else if (key == GDK_KEY_b || key == GDK_KEY_f) {
		step = alt ? GTK_MOVEMENT_WORDS : GTK_MOVEMENT_LOGICAL_POSITIONS;
		g_signal_emit_by_name(entry, "move-cursor", step,
		    key == GDK_KEY_b ? -1 : 1, FALSE);
	} else if (ctrl && key == GDK_KEY_y && killbuf) {
		gtk_editable_insert_text(edit, killbuf, -1, &pos);
		gtk_editable_set_position(edit, pos);
	} else if (ctrl && key == GDK_KEY_h) {
		if (pos > start)
			gtk_editable_delete_text(edit, pos - 1, pos);
	} else if (ctrl && (key == GDK_KEY_u || key == GDK_KEY_k ||
	    key == GDK_KEY_w)) {
		if (key == GDK_KEY_k) {
			start = pos;
		} else {
			end = pos;
			if (key == GDK_KEY_w) {
				p = g_utf8_offset_to_pointer(s, pos);
				while (pos > start && p[-1] == ' ') {
					p--;
					pos--;
				}
				while (pos > start && p[-1] != ' ' &&
				    (!shift || p[-1] != '/')) {
					p = g_utf8_prev_char(p);
					pos--;
				}
				start = pos;
			}
		}
		if (start < end) {
			g_free(killbuf);
			killbuf = gtk_editable_get_chars(edit, start, end);
			gtk_editable_delete_text(edit, start, end);
		}
	} else if (alt && (key == GDK_KEY_d || key == GDK_KEY_BackSpace)) {
		g_signal_emit_by_name(entry, "delete-from-cursor",
		    GTK_DELETE_WORD_ENDS, key == GDK_KEY_d ? 1 : -1);
	} else {
		return 0;
	}
	return 1;
}

static void
prompt(const char *text)
{
	char *line;

	cursor = NULL;
	if (timeout) {
		g_source_remove(timeout);
		timeout = 0;
	}
	cur->host->set_focus(cur->host, 0);
	gtk_widget_hide(status);
	gtk_widget_show_all(bar);
	gtk_widget_grab_focus(entry);
	g_idle_add(entryfocus, NULL);
	if (g_str_has_prefix(text, ":open-current")) {
		line = g_strconcat(":open", text + strlen(":open-current"),
		    " ", cur->url, NULL);
	} else {
		line = g_strdup(text);
	}
	gtk_entry_set_text(GTK_ENTRY(entry), line);
	gtk_editable_set_position(GTK_EDITABLE(entry), -1);
	g_free(line);
}

static gboolean
editkey(GtkWidget *widget, GdkEventKey *event, void *data)
{
	char *s;
	int dir, key;

	if (!gtk_widget_get_visible(entry))
		return FALSE;
	if (linekey(event))
		return TRUE;
	key = event->keyval;
	if (event->state & GDK_CONTROL_MASK) {
		if ((key == GDK_KEY_c || key == GDK_KEY_C) && selected >= 0) {
			gtk_clipboard_set_text(gtk_clipboard_get(key == GDK_KEY_C ?
			    GDK_SELECTION_PRIMARY : GDK_SELECTION_CLIPBOARD),
			    g_array_index(choices, Choice, selected).url, -1);
			return TRUE;
		}
		if (key == GDK_KEY_bracketleft)
			key = GDK_KEY_Escape;
		else if (key == GDK_KEY_m || key == GDK_KEY_j)
			key = GDK_KEY_Return;
		else if (key == GDK_KEY_i)
			key = GDK_KEY_Tab;
	}
	if (!nchoices && (key == GDK_KEY_Up || key == GDK_KEY_Down)) {
		recall(key == GDK_KEY_Up);
		return TRUE;
	}
	if (key == GDK_KEY_Page_Down || key == GDK_KEY_Page_Up ||
	    key == GDK_KEY_Tab || key == GDK_KEY_ISO_Left_Tab ||
	    key == GDK_KEY_Up || key == GDK_KEY_Down) {
		if (!nchoices)
			return TRUE;
		dir = key == GDK_KEY_Tab || key == GDK_KEY_Down ? 1 : -1;
		if (key == GDK_KEY_Page_Down || key == GDK_KEY_Page_Up)
			dir = (key == GDK_KEY_Page_Down ? 1 : -1) *
			    MIN(nchoices, (int)G_N_ELEMENTS(rows));
		if (selected < 0 && dir < 0)
			selected = 0;
		selected = (selected + dir + nchoices) % nchoices;
		paintmenu();
		cycling = 1;
		gtk_entry_set_text(GTK_ENTRY(entry),
		    g_array_index(choices, Choice, selected).text);
		gtk_editable_set_position(GTK_EDITABLE(entry), -1);
		cycling = 0;
		return TRUE;
	}
	if (key != GDK_KEY_Escape && key != GDK_KEY_Return &&
	    key != GDK_KEY_KP_Enter)
		return FALSE;
	s = g_strdup(gtk_entry_get_text(GTK_ENTRY(entry)));
	if (key != GDK_KEY_Escape)
		remember(s);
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

static int
session(int save)
{
	GString *buf;
	GList *p;
	Tab *t, *active = NULL;
	char *file, *data, **lines;
	int i, ok = 1;

	if (private)
		return 0;
	file = g_build_filename(g_get_user_config_dir(), "surf", "session", NULL);
	if (save) {
		buf = g_string_new(NULL);
		for (p = pages; p; p = p->next) {
			t = p->data;
			if (strpbrk(t->url, "\r\n"))
				continue;
			if (t->pinned)
				g_string_append_printf(buf, "%c\t%s\n",
				    t == cur ? 'P' : 'p', t->url);
			else
				g_string_append_printf(buf, "%s%s\n",
				    t == cur && p->next ? "a\t" : "", t->url);
		}
		ok = g_file_set_contents_full(file, buf->str, buf->len,
		    G_FILE_SET_CONTENTS_CONSISTENT, 0600, NULL);
		if (!ok)
			message("Cannot save session");
		g_string_free(buf, TRUE);
	} else if (g_file_get_contents(file, &data, NULL, NULL)) {
		lines = g_strsplit(data, "\n", -1);
		for (i = 0; lines[i]; i++) {
			if (g_str_has_prefix(lines[i], "p\t") ||
			    g_str_has_prefix(lines[i], "P\t")) {
				load(lines[i] + 2, 1);
				cur->pinned = 1;
				movetab(cur, pincount() - 1);
				if (*lines[i] == 'P')
					active = cur;
			} else if (g_str_has_prefix(lines[i], "a\t")) {
				load(lines[i] + 2, 1);
				active = cur;
			} else if (*lines[i]) {
				load(lines[i], 1);
			}
		}
		if (active)
			selecttab(active);
		else
			refresh();
		g_strfreev(lines);
		g_free(data);
	}
	g_free(file);
	return ok;
}

static void
closeall(void)
{
	GList *p;

	if (quitting)
		return;
	if (!session(1) && restarting) {
		restarting = 0;
		return;
	}
	quitting = 1;
	hidepanel();
	restorejs();
	commandfile(1);
	for (p = auxwindows; p; p = p->next) {
		cef_browser_host_t *host;
		cef_browser_t *b = p->data;

		host = b->get_host(b);
		host->close_browser(host, 1);
		DROP(host);
	}
	for (p = pages; p; p = p->next)
		closetab(p->data);
}

const char *
pinprogram(void)
{
	return private == TOR ? "tpin" : private == I2P ? "ipin" : "pin";
}

static void
restorejs(void)
{
	cef_request_context_t *ctx;
	cef_string_t url;
	GHashTableIter iter;
	void *key, *value;

	if (!jsorigins)
		return;
	ctx = cef_request_context_get_global_context();
	g_hash_table_iter_init(&iter, jsorigins);
	while (g_hash_table_iter_next(&iter, &key, &value)) {
		url = utf16(key);
		ctx->set_content_setting(ctx, &url, &url,
		    CEF_CONTENT_SETTING_TYPE_JAVASCRIPT, GPOINTER_TO_INT(value));
		cef_string_clear(&url);
	}
	DROP(&ctx->base);
	g_hash_table_unref(jsorigins);
	jsorigins = NULL;
}

static void
toggle(int js)
{
	cef_request_context_t *ctx;
	cef_string_t url;
	cef_content_setting_types_t type;
	int block, old;
	GUri *parsed;
	char *origin, *msg;

	parsed = g_uri_parse(cur->url, G_URI_FLAGS_ENCODED, NULL);
	if (!parsed || !g_uri_get_host(parsed) ||
	    (strcmp(g_uri_get_scheme(parsed), "https") &&
	    strcmp(g_uri_get_scheme(parsed), "http"))) {
		if (parsed)
			g_uri_unref(parsed);
		message("Open a website to change site settings");
		return;
	}
	origin = g_uri_join(G_URI_FLAGS_ENCODED, g_uri_get_scheme(parsed),
	    NULL, g_uri_get_host(parsed), g_uri_get_port(parsed), "/", NULL, NULL);
	g_uri_unref(parsed);
	ctx = cur->host->get_request_context(cur->host);
	type = js ? CEF_CONTENT_SETTING_TYPE_JAVASCRIPT :
	    CEF_CONTENT_SETTING_TYPE_IMAGES;
	url = utf16(origin);
	old = ctx->get_content_setting(ctx, &url, &url, type);
	if (js && !private) {
		if (!jsorigins)
			jsorigins = g_hash_table_new_full(g_str_hash, g_str_equal,
			    g_free, NULL);
		if (!g_hash_table_contains(jsorigins, origin))
			g_hash_table_insert(jsorigins, g_strdup(origin),
			    GINT_TO_POINTER(old == CEF_CONTENT_SETTING_VALUE_BLOCK ?
			    old : CEF_CONTENT_SETTING_VALUE_DEFAULT));
	}
	block = old != CEF_CONTENT_SETTING_VALUE_BLOCK;
	ctx->set_content_setting(ctx, &url, &url, type, block ?
	    CEF_CONTENT_SETTING_VALUE_BLOCK : CEF_CONTENT_SETTING_VALUE_ALLOW);
	cef_string_clear(&url);
	DROP(&ctx->base);
	msg = g_strdup_printf("%s %s for %s", js ? "JavaScript" : "Images",
	    block ? "off" : "on", origin);
	message(msg);
	g_free(msg);
	g_free(origin);
	cur->browser->reload(cur->browser);
}

static void
darkmode(void)
{
	GList *p;
	Tab *t;

	forced = !forced;
	for (p = pages; p; p = p->next) {
		t = p->data;
		if (!t->closing)
			emulate(t, "Emulation.setAutoDarkModeOverride",
			    forced ? "{\"enabled\":true}" : "{}");
	}
}

static void
pasted(GtkClipboard *cb, const char *text, void *data)
{
	if (text && cur)
		load(text, GPOINTER_TO_INT(data));
}

static void
copytext(const char *text, int primary)
{
	GdkAtom atom;

	atom = primary ? GDK_SELECTION_PRIMARY : GDK_SELECTION_CLIPBOARD;
	gtk_clipboard_set_text(gtk_clipboard_get(atom), text, -1);
	message(primary ? "Copied to primary selection" : "Copied");
}

static void
yank(const char *arg)
{
	GUri *url;
	char *value, *addr;
	int primary;

	primary = !strcmp(arg, "-s") || g_str_has_suffix(arg, " -s");
	url = g_uri_parse(cur->url, G_URI_FLAGS_ENCODED, NULL);
	addr = url ? g_uri_to_string_partial(url, G_URI_HIDE_USERINFO) :
	    g_strdup(cur->url);
	if (g_str_has_prefix(arg, "title"))
		value = g_strdup(cur->title);
	else if (g_str_has_prefix(arg, "domain") && url && g_uri_get_host(url))
		value = g_uri_join(G_URI_FLAGS_ENCODED, g_uri_get_scheme(url),
		    NULL, g_uri_get_host(url), g_uri_get_port(url), "", NULL, NULL);
	else if (g_str_has_prefix(arg, "inline"))
		value = g_strdup_printf("[%s](%s)", cur->title, addr);
	else if (g_str_has_prefix(arg, "pretty-url"))
		value = g_uri_unescape_string(addr, NULL);
	else
		value = NULL;
	copytext(value && g_utf8_validate(value, -1, NULL) ? value : addr,
	    primary);
	if (url)
		g_uri_unref(url);
	g_free(value);
	g_free(addr);
}

static void
navigate(const char *arg)
{
	char *js;
	int tab, prev;

	tab = g_str_has_suffix(arg, " -t");
	prev = g_str_has_prefix(arg, "prev");
	if (prev || g_str_has_prefix(arg, "next")) {
		js = g_strdup_printf("(()=>{const pat=/%s/i,"
		    "a=document.querySelector('%s')||"
		    "[...document.querySelectorAll('a[href],button')]"
		    ".find(e=>pat.test(e.innerText.trim()));"
		    "if(a&&a.href&&/^https?:/.test(a.href))%s;"
		    "else if(a&&!a.href)a.click()})()",
		    prev ? "^(prev(ious)?|back|older)\\b|^[<«←≪]+$" :
		    "^(next|more|newer|continue)\\b|^[>»→≫]+$",
		    prev ? "[rel~=prev],[rel~=previous],a.nav-prev" :
		    "[rel~=next],a.nav-next",
		    tab ? "open(a.href,'_blank','noopener')" :
		    "location.assign(a.href)");
	} else if (g_str_has_prefix(arg, "up") || !strcmp(arg, "strip")) {
		js = g_strdup_printf("(()=>{const u=new URL(location.href);"
		    "u.hash=u.search='';%s;%s})()",
		    !strcmp(arg, "strip") ? "" :
		    "if(u.pathname==='/')return;"
		    "u.pathname=u.pathname.replace(/\\/[^/]+\\/?$/,'')",
		    tab ? "open(u.href,'_blank','noopener')" :
		    "location.assign(u.href)");
	} else if (!strcmp(arg, "increment") || !strcmp(arg, "decrement")) {
		js = g_strdup_printf("(()=>{const u=new URL(location.href);"
		    "for(const k of ['search','pathname']){"
		    "const s=u[k],m=[...s.matchAll(/%%[\\da-f]{2}|\\d+/gi)]"
		    ".filter(v=>v[0][0]!=='%%').pop();if(!m)continue;"
		    "const n=BigInt(m[0])%s;if(n<0n)return;"
		    "u[k]=s.slice(0,m.index)+String(n).padStart("
		    "m[0].startsWith('0')?m[0].length:0,'0')+"
		    "s.slice(m.index+m[0].length);location.assign(u.href);"
		    "return}})()", *arg == 'i' ? "+1n" : "-1n");
	} else {
		message("Unknown navigation");
		return;
	}
	script(js);
	g_free(js);
}

static void
saveurl(const char *url)
{
	cef_string_t addr;

	addr = utf16(url);
	cur->host->start_download(cur->host, &addr);
	cef_string_clear(&addr);
}

/* Only the two explicitly bound local helpers may return input actions.
 * Discard replies after a navigation, focus change or tab switch. */
static void
wipe(char *s, size_t n)
{
	volatile char *p = s;

	while (n--)
		*p++ = 0;
}

typedef struct {
	unsigned int generation;
	int proton;
} Fill;

static int
mainfocus(void)
{
	cef_frame_t *f;
	int ok;

	if (!cur || cur->closing || gtk_widget_get_visible(entry) ||
	    !g_str_has_prefix(cur->url, "https://"))
		return 0;
	f = cur->browser->get_focused_frame(cur->browser);
	if (!f)
		return 0;
	ok = f->is_main(f);
	DROP(f);
	return ok;
}

static void
literalkey(const char *arg)
{
	cef_key_event_t ev = { 0 };
	cef_browser_host_t *h;
	gunichar ch;

	h = cur->host;
	ev.size = sizeof(ev);
	if (!strcmp(arg, "<Tab>")) {
		ev.windows_key_code = 9;
		ev.native_key_code = XKeysymToKeycode(display, XK_Tab);
		ev.type = KEYEVENT_RAWKEYDOWN;
		h->send_key_event(h, &ev);
		ev.type = KEYEVENT_KEYUP;
		h->send_key_event(h, &ev);
		return;
	}
	if (!strcmp(arg, "\" \""))
		ch = ' ';
	else if (*arg == '\\' && arg[1] && !*g_utf8_next_char(arg + 1))
		ch = g_utf8_get_char(arg + 1);
	else
		return;
	if (ch < 32 || ch > 65535)
		return;
	ev.type = KEYEVENT_CHAR;
	ev.character = ev.unmodified_character = ch;
	ev.windows_key_code = ch;
	h->send_key_event(h, &ev);
}

static void
filled(GObject *obj, GAsyncResult *res, void *data)
{
	Fill *fill = data;
	GSubprocess *proc;
	char *line, *next, *out = NULL;
	size_t n;

	proc = G_SUBPROCESS(obj);
	if (!g_subprocess_communicate_utf8_finish(proc, res, &out, NULL, NULL) ||
	    !g_subprocess_get_successful(proc)) {
		message("Password helper cancelled or unavailable");
	} else if (out && fill->generation == generation && mainfocus()) {
		for (line = out; line && *line; line = next) {
			next = strchr(line, '\n');
			if (next)
				*next++ = '\0';
			n = strlen(line);
			if (fill->proton && g_str_has_prefix(line, "jseval -q "))
				script(line + 10);
			else if (!fill->proton && g_str_has_prefix(line, "fake-key "))
				literalkey(line + 9);
			else if (!strcmp(line, "mode-enter insert"))
				command("insert");
			wipe(line, n);
		}
	} else {
		message("Fill cancelled after page change");
	}
	if (out)
		wipe(out, strlen(out));
	g_free(out);
	g_free(fill);
}

static void
fillform(int proton, int otp)
{
	GSubprocessLauncher *launcher;
	GSubprocess *proc;
	Fill *fill;
	char *path;

	if (!mainfocus()) {
		message("Select an HTTPS page in the main frame");
		return;
	}
	path = proton ? g_build_filename(g_get_user_config_dir(), "qutebrowser",
	    "userscripts", "pp", NULL) :
	    g_strdup("/usr/share/qutebrowser/userscripts/qute-pass");
	launcher = g_subprocess_launcher_new(G_SUBPROCESS_FLAGS_STDOUT_PIPE |
	    G_SUBPROCESS_FLAGS_STDERR_SILENCE);
	g_subprocess_launcher_setenv(launcher, "QUTE_URL", cur->url, TRUE);
	g_subprocess_launcher_setenv(launcher, "QUTE_FIFO", "/dev/stdout", TRUE);
	proc = g_subprocess_launcher_spawn(launcher, NULL, path,
	    otp ? "totp" : NULL, NULL);
	g_object_unref(launcher);
	g_free(path);
	if (!proc) {
		message("Cannot start password helper");
		return;
	}
	fill = g_new0(Fill, 1);
	fill->generation = ++generation;
	fill->proton = proton;
	g_subprocess_communicate_utf8_async(proc, NULL, NULL, filled, fill);
	g_object_unref(proc);
}

void
command(const char *text)
{
	static const Key scroll[] = {
		{ "up", "scrollBy(0,-innerHeight/10)" },
		{ "down", "scrollBy(0,innerHeight/10)" },
		{ "left", "scrollBy(-innerWidth/10,0)" },
		{ "right", "scrollBy(innerWidth/10,0)" },
		{ "full-up", "scrollBy(0,-innerHeight)" },
		{ "full-down", "scrollBy(0,innerHeight)" },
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
	char *cmd, *s, *end;
	double zoom;
	size_t i;
	int tab, bg, primary;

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
	bg = !strcmp(arg, "-b") || g_str_has_prefix(arg, "-b ");
#define IS(x) (!strcmp(cmd, x))
	if (IS("incog") || IS("tor") || IS("i2p")) {
		openwindow(cmd, arg);
	} else if ((IS("open") || IS("o")) &&
	    (!strcmp(arg, "-p") || g_str_has_prefix(arg, "-p "))) {
		openwindow("incog", arg + 2);
	} else if (private && (g_str_has_prefix(cmd, "quickmark-") ||
	    g_str_has_prefix(cmd, "bookmark-") || IS("history") ||
	    IS("go") || IS("ext") || IS("extensions") || IS("w") ||
	    IS("session-save") || IS("session-load") || IS("restart"))) {
		message("Unavailable in private windows");
	} else if (proxied && (IS("mpv") || IS("zotero") || IS("rss") ||
	    IS("hint-image") || IS("hint-download") || IS("hint-zotero"))) {
		message("External network actions are off in proxy windows");
	} else if (IS("open") || IS("o") || IS("tabnew") || IS("bookmark-load")) {
		if (tab || bg)
			arg += 2 + strspn(arg + 2, " ");
		load(arg, bg ? 2 : tab || IS("tabnew"));
	} else if (IS("history") || IS("bookmark-list")) {
		prompt(IS("history") ? ":history " : ":bookmark-load ");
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
	} else if (IS("navigate")) {
		navigate(arg);
	} else if (IS("download")) {
		saveurl(cur->url);
	} else if (IS("view-source")) {
		s = g_strconcat("view-source:", cur->url, NULL);
		newtab(s, 0);
		g_free(s);
	} else if (IS("reload") && strcmp(arg, "-f")) {
		b->reload(b);
	} else if (IS("reload!") || IS("reload")) {
		b->reload_ignore_cache(b);
	} else if (IS("stop")) {
		b->stop_load(b);
	} else if (IS("tab-next") || IS("tab-prev")) {
		tabpos(IS("tab-next") ? "+" : "-", 0);
	} else if (IS("tab-focus") || IS("tab-select") || IS("tab-move")) {
		tabpos(arg, IS("tab-move"));
	} else if (IS("tab-only")) {
		onlytab();
	} else if (IS("tab-clone")) {
		newtab(cur->url, 0);
	} else if (IS("tab-pin")) {
		cur->pinned = !cur->pinned;
		tabpos(cur->pinned ? "start" : "end", 1);
		message(cur->pinned ? "Tab pinned" : "Tab unpinned");
	} else if (IS("home")) {
		load("about:blank", 0);
	} else if (IS("tab-mute")) {
		h->set_audio_muted(h, !h->is_audio_muted(h));
	} else if (IS("tab-close")) {
		if (pages->next) {
			Tab *old;

			old = cur;
			if (!strcmp(arg, "-o") && pages->data != cur)
				tabpos("-", 0);
			closetab(old);
		} else {
			closeall();
		}
	} else if (IS("undo") && lastclosed) {
		load(lastclosed, 1);
	} else if (IS("insert")) {
		insert = 1;
		refresh();
	} else if (IS("focus-input")) {
		script("(()=>{for(const e of document.querySelectorAll("
		    "'input:not([type=hidden]),textarea,[contenteditable]'))"
		    "if(e.offsetWidth&&!e.disabled&&!e.readOnly){"
		    "e.focus();break}})()");
	} else if (IS("passthrough")) {
		passthrough = 1;
		refresh();
	} else if (IS("search")) {
		find(arg, 1, 0);
	} else if (IS("prev") || IS("next") ||
	    IS("search-next") || IS("search-prev")) {
		find(lastfind, IS("next") || IS("search-next") ?
		    findforward : !findforward, 1);
	} else if (IS("zoom") && *arg) {
		zoom = g_ascii_strtod(arg, &end);
		if ((!*end || !strcmp(end, "%")) && zoom >= 25 && zoom <= 500)
			h->set_zoom_level(h, log(zoom / 100) / log(1.2));
		else
			message("Zoom must be between 25% and 500%");
	} else if (IS("zoom-in") || IS("zoom-out") || IS("zoom-reset") ||
	    IS("zoom")) {
		zoom = h->get_zoom_level(h);
		h->set_zoom_level(h, IS("zoom-reset") || IS("zoom") ? 0 :
		    zoom + (IS("zoom-in") ? 1 : -1));
	} else if (IS("yank")) {
		yank(arg);
	} else if (IS("paste")) {
		primary = !strcmp(arg, "-s") || g_str_has_suffix(arg, " -s");
		gtk_clipboard_request_text(gtk_clipboard_get(primary ?
		    GDK_SELECTION_PRIMARY : GDK_SELECTION_CLIPBOARD),
		    pasted, GINT_TO_POINTER(tab));
	} else if (IS("print")) {
		h->print(h);
	} else if (IS("style-toggle")) {
		styles = !styles;
		b->reload(b);
	} else if (IS("inspector") && inspector) {
		info.size = sizeof(info);
		settings.size = sizeof(settings);
		h->show_dev_tools(h, &info, NULL, &settings, NULL);
	} else if (IS("pass") || IS("pp")) {
		fillform(IS("pp"), !strcmp(arg, "totp"));
	} else if (IS("darkmode")) {
		darkmode();
	} else if (IS("js") || IS("images")) {
		toggle(IS("js"));
	} else if (IS("status-toggle") || IS("tabs-toggle") || IS("bars-toggle")) {
		if (!IS("tabs-toggle"))
			showstatus = !showstatus;
		if (!IS("status-toggle"))
			showtabs = !showtabs;
		hidepanel();
		gtk_widget_set_visible(tabs, showtabs);
		refresh();
	} else if (IS("restart")) {
		if (*arg) {
			message("Expected :restart without arguments");
		} else if (!executable || access(executable, X_OK) < 0 ||
		    !g_file_test(executable, G_FILE_TEST_IS_REGULAR)) {
			message("Cannot find the Surf executable");
		} else {
			restarting = 1;
			closeall();
		}
	} else if (IS("q") || IS("quit") || IS("wq")) {
		closeall();
	} else if (IS("w") || IS("session-save") || IS("session-load")) {
		session(!IS("session-load"));
	} else if (IS("hint") || g_str_has_prefix(cmd, "hint-")) {
		hint(cmd, 0);
	} else if (!action(text, cur->url, cur->title)) {
		message("Unknown command");
	}
#undef IS
	g_free(cmd);
}

static void
counted(const char *cmd, int n)
{
	char *s;
	int pos, total;

	if (!n) {
		command(cmd);
		return;
	}
	if (!strcmp(cmd, "top") || !strcmp(cmd, "bottom")) {
		s = g_strdup_printf("scrollTo(0,(document.scrollingElement."
		    "scrollHeight-innerHeight)*%d/100)", MIN(n, 100));
		script(s);
		g_free(s);
	} else if (!strcmp(cmd, "tab-next") || !strcmp(cmd, "tab-prev")) {
		pos = g_list_index(pages, cur);
		total = g_list_length(pages);
		n = (n % total) * (!strcmp(cmd, "tab-next") ? 1 : -1);
		selecttab(g_list_nth_data(pages, (pos + total + n) % total));
	} else if (!strcmp(cmd, ":tab-focus ") || !strcmp(cmd, ":tab-select ")) {
		s = g_strdup_printf("tab-focus %d", n);
		command(s);
		g_free(s);
	} else if (!strcmp(cmd, "zoom")) {
		s = g_strdup_printf("zoom %d", n);
		command(s);
		g_free(s);
	} else if (!strcmp(cmd, "down") || !strcmp(cmd, "up")) {
		s = g_strdup_printf("scrollBy(0,innerHeight*%d/10)",
		    !strcmp(cmd, "down") ? n : -n);
		script(s);
		g_free(s);
	} else {
		command(cmd);
	}
}

static int
keyevent(cef_keyboard_handler_t *self, cef_browser_t *browser,
    const cef_key_event_t *ev, cef_event_handle_t event, int *shortcut)
{
	const char *cmd;
	KeySym key;
	size_t len;
	int ctrl, shift, n;

	if (browser && panelbrowser && browser->get_identifier(browser) ==
	    panelbrowser->get_identifier(panelbrowser)) {
		DROP(browser);
		if (ev->type == KEYEVENT_RAWKEYDOWN && ev->windows_key_code == 27) {
			panelfocus = 1;
			hidepanel();
			return 1;
		}
		return 0;
	}
	if (browser)
		DROP(browser);
	if (gtk_widget_get_visible(entry))
		return 1;
	if (!cur || kiosk || ev->type != KEYEVENT_RAWKEYDOWN)
		return 0;
	ctrl = !!(ev->modifiers & EVENTFLAG_CONTROL_DOWN);
	shift = !!(ev->modifiers & EVENTFLAG_SHIFT_DOWN);
	key = XkbKeycodeToKeysym(display, ev->native_key_code, 0, shift);
	if (passthrough) {
		if (!shift || key != XK_Escape)
			return 0;
		passthrough = 0;
		refresh();
		return 1;
	}
	if (ctrl && key == XK_bracketleft)
		key = XK_Escape;
	if (ev->modifiers & EVENTFLAG_ALT_DOWN) {
		if (ctrl && key == XK_p) {
			command("print");
		} else if (key >= XK_1 && key <= XK_9) {
			chord[0] = key;
			chord[1] = '\0';
			tabpos(key == XK_9 ? "-1" : chord, 0);
		} else if (key == XK_m) {
			command("tab-mute");
		} else {
			return 0;
		}
		chord[0] = count = 0;
		return 1;
	}
	if (key == XK_F5 || (ctrl && (key == XK_Page_Up ||
	    key == XK_Page_Down || key == XK_Tab))) {
		chord[0] = count = 0;
		if (key == XK_F5)
			command(ctrl ? "reload!" : "reload");
		else if (key == XK_Tab)
			command("tab-focus last");
		else
			command(key == XK_Page_Up ? "tab-prev" : "tab-next");
		return 1;
	}
	if (ctrl && (key == XK_c) && !ev->focus_on_editable_field) {
		command("stop");
		return 1;
	}
	if (key == XK_Escape) {
		hidepanel();
		chord[0] = count = insert = 0;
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
	if (!ctrl && !chord[0] && key >= XK_0 && key <= XK_9 &&
	    (count || key != XK_0)) {
		count = MIN(count * 10 + (int)(key - XK_0), 9999);
		return 1;
	}
	len = ctrl ? 0 : strlen(chord);
	if (len >= sizeof(chord) - 1)
		len = 0;
	chord[len++] = key;
	chord[len] = '\0';
	cmd = binding(chord, ctrl);
	n = count;
	if (!cmd || *cmd)
		chord[0] = count = 0;
	if (cmd && *cmd)
		counted(cmd, n);
	return cmd != NULL;
}

enum {
	CLICK = 1, IMAGE, DOWNLOAD, ZOTERO, TAB, BG, YANK, PRIMARY, FILL,
	FILLTAB, IMG, IMGTAB, SAVE, INPUT
};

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
	} else if (t->mode == YANK || t->mode == PRIMARY) {
		copytext(url, t->mode == PRIMARY);
	} else if (t->mode == TAB || t->mode == BG || t->mode == IMGTAB) {
		load(url, t->mode == BG ? 2 : 1);
	} else if (t->mode == IMG) {
		load(url, 0);
	} else if (t->mode == FILL || t->mode == FILLTAB) {
		target = g_strconcat(t->mode == FILL ? ":open " :
		    ":open -t ", url, NULL);
		prompt(target);
		g_free(target);
	} else if (t->mode == SAVE) {
		saveurl(url);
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
		static const char *hintmodes[] = {
			"", "hint", "hint-image", "hint-download", "hint-zotero",
			"hint-tab", "hint-bg", "hint-yank", "hint-primary",
			"hint-fill", "hint-fill-tab", "hint-img", "hint-img-tab",
			"hint-save", "hint-input"
		};
		size_t i;

		for (i = 1; i < G_N_ELEMENTS(hintmodes); i++)
			if (!strcmp(mode, hintmodes[i]))
				break;
		if (i == G_N_ELEMENTS(hintmodes)) {
			message("Unknown hint mode");
			return;
		}
		hinting = i;
		if (hinting == CLICK)
			selector = "a[href],button,input,textarea,select,[role=button]";
		else if (hinting == INPUT)
			selector = "input:not([type=hidden]),textarea,[contenteditable]";
		else if (hinting == IMG || hinting == IMGTAB || hinting == IMAGE)
			selector = "img";
		else
			selector = "a[href]";
		js = g_strdup_printf("(()=>{let n=0;window.surfHints=[];"
		    "for(const a of document.querySelectorAll('%s')){"
		    "let r=a.getBoundingClientRect();if(!r.width||!r.height||"
		    "r.top<0||r.top>=innerHeight||r.left<0||r.left>=innerWidth)"
		    "continue;let e=document.createElement('span');"
		    "e.style.cssText='position:fixed;z-index:2147483647;"
		    "background:%s;color:%s;border:1px solid %s;"
		    "font:bold 13px monospace;padding:1px 3px;pointer-events:none;"
		    "left:'+r.left+'px;top:'+r.top+'px';"
		    "e.textContent=String.fromCharCode(97+n++);"
		    "document.documentElement.append(e);surfHints.push([a,e]);"
		    "if(n===26)break}})()", selector, private ? "#2a2618" : dark ? "#493c20" : "#ffedb9",
		    dark ? "#f1f1f1" : "#191918", dark ? "#edc470" : "#825b06");
		script(js);
		g_free(js);
		return;
	}
	js = g_strdup_printf("(()=>{let h=window.surfHints||[];"
	    "h.forEach(p=>p[1].remove());let a=h[%d]?.[0];"
	    "delete window.surfHints;if(!a)return '';"
	    "%s})()", key - 'a', hinting == CLICK ?
	    "a.focus();a.click()" : hinting == INPUT ? "a.focus()" :
	    "return a.currentSrc||a.href||''");
	if (hinting == CLICK || hinting == INPUT || key == 27) {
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
	newtab(data, 0);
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

/* With X11 focus on the parent and the pointer over the strip, the
 * window receives shortcuts directly instead of the Chromium child. */
static gboolean
stripkey(GtkWidget *w, GdkEventKey *event, void *data)
{
	cef_key_event_t ev = { 0 };

	if (!cur || panelhost || gtk_widget_get_visible(entry))
		return FALSE;
	ev.type = KEYEVENT_RAWKEYDOWN;
	ev.native_key_code = event->hardware_keycode;
	if (event->state & GDK_CONTROL_MASK)
		ev.modifiers |= EVENTFLAG_CONTROL_DOWN;
	if (event->state & GDK_SHIFT_MASK)
		ev.modifiers |= EVENTFLAG_SHIFT_DOWN;
	if (event->state & GDK_MOD1_MASK)
		ev.modifiers |= EVENTFLAG_ALT_DOWN;
	return keyevent(NULL, NULL, &ev, NULL, NULL);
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
	g_signal_connect(win, "key-press-event", G_CALLBACK(stripkey), NULL);
	gtk_widget_add_events(win, GDK_BUTTON_PRESS_MASK);
	g_signal_connect(win, "button-press-event", G_CALLBACK(blankclick), NULL);
	box = gtk_box_new(GTK_ORIENTATION_VERTICAL, 0);
	gtk_container_add(GTK_CONTAINER(win), box);
	topbar(box);
	stack = gtk_stack_new();
	gtk_box_pack_start(GTK_BOX(box), stack, TRUE, TRUE, 0);
	status = label(box);
	menu = gtk_box_new(GTK_ORIENTATION_VERTICAL, 0);
	gtk_box_pack_start(GTK_BOX(box), menu, FALSE, FALSE, 0);
	heading = label(menu);
	choices = g_array_new(FALSE, FALSE, sizeof(Choice));
	g_array_set_clear_func(choices, freechoice);
	for (i = 0; i < G_N_ELEMENTS(rows); i++) {
		rows[i] = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 0);
		gtk_box_pack_start(GTK_BOX(menu), rows[i], FALSE, FALSE, 0);
		names[i] = label(rows[i]);
		gtk_label_set_width_chars(GTK_LABEL(names[i]), 40);
		gtk_label_set_max_width_chars(GTK_LABEL(names[i]), 40);
		urls[i] = label(rows[i]);
		gtk_box_set_child_packing(GTK_BOX(rows[i]), urls[i], TRUE,
		    TRUE, 0, GTK_PACK_START);
	}
	bar = gtk_event_box_new();
	gtk_widget_add_events(bar, GDK_KEY_PRESS_MASK | GDK_KEY_RELEASE_MASK);
	g_signal_connect(bar, "key-press-event", G_CALLBACK(forwardkey), NULL);
	gtk_box_pack_start(GTK_BOX(box), bar, FALSE, FALSE, 0);
	entry = gtk_entry_new();
	gtk_container_add(GTK_CONTAINER(bar), entry);
	g_signal_connect(entry, "key-press-event", G_CALLBACK(editkey), NULL);
	g_signal_connect(entry, "changed", G_CALLBACK(changed), NULL);
	watchtheme();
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
blockfile(char *file)
{
	char *buf, *next, *p;

	if (g_file_get_contents(file, &buf, NULL, NULL)) {
		if (!blocked)
			blocked = g_hash_table_new_full(g_str_hash, g_str_equal,
		    g_free, NULL);
		for (p = buf; p && *p; p = next) {
			next = strchr(p, '\n');
			if (next)
				*next++ = '\0';
			g_strstrip(p);
			if (*p && *p != '#' && !strpbrk(p, " \t") &&
			    !g_hash_table_contains(blocked, p))
				g_hash_table_add(blocked, g_ascii_strdown(p, -1));
		}
		g_free(buf);
	}
	g_free(file);
}

static const char *
siteagent(const char *host)
{
	if (!strcmp(host, "accounts.google.com") ||
	    !strcmp(host, "docs.google.com") || !strcmp(host, "drive.google.com"))
		return "Mozilla/5.0 (X11; Linux x86_64; rv:149.0) "
		    "Gecko/20100101 Firefox/149.0";
	if (!strcmp(host, "slack.com") || g_str_has_suffix(host, ".slack.com"))
		return "Mozilla/5.0 (X11; Linux x86_64) AppleWebKit/537.36 "
		    "(KHTML, like Gecko) Chrome/99 Safari/537.36";
	if (!strcmp(host, "chatgpt.com") || !strcmp(host, "openai.com") ||
	    g_str_has_suffix(host, ".openai.com"))
		return "Mozilla/5.0 (X11; Linux x86_64) AppleWebKit/537.36 "
		    "(KHTML, like Gecko) Chrome/134.0.6998.208 Safari/537.36";
	return NULL;
}

static cef_return_value_t
headers(cef_resource_request_handler_t *self, cef_browser_t *browser,
    cef_frame_t *frame, cef_request_t *request, cef_callback_t *callback)
{
	cef_string_userfree_t addr;
	cef_string_t key, value;
	const char *agent = NULL;
	char *url;
	GUri *parsed;

	if (browser)
		DROP(browser);
	if (frame)
		DROP(frame);
	DROP(callback);
	if (!private) {
		addr = request->get_url(request);
		url = utf8(addr);
		cef_string_userfree_free(addr);
		parsed = g_uri_parse(url, G_URI_FLAGS_ENCODED, NULL);
		g_free(url);
		if (parsed && g_uri_get_host(parsed) &&
		    !strcmp(g_uri_get_scheme(parsed), "https"))
			agent = siteagent(g_uri_get_host(parsed));
		if (parsed)
			g_uri_unref(parsed);
	}
	if (private || agent) {
		key = utf16(private ? "Sec-GPC" : "User-Agent");
		value = utf16(private ? "1" : agent);
		request->set_header_by_name(request, &key, &value, 1);
		cef_string_clear(&key);
		cef_string_clear(&value);
	}
	DROP(request);
	return RV_CONTINUE;
}

static cef_resource_request_handler_t filterhandler = {
	.base = BASE(cef_resource_request_handler_t),
	.on_before_resource_load = headers
};

static cef_resource_request_handler_t *
resource(cef_request_handler_t *self, cef_browser_t *browser,
    cef_frame_t *frame, cef_request_t *request, int navigation,
    int download, const cef_string_t *initiator, int *disable)
{
	cef_string_userfree_t value;
	const char *host;
	GUri *parsed;
	char *url;
	int modify;

	if (browser)
		DROP(browser);
	if (frame)
		DROP(frame);
	if (private && !blocked) {
		DROP(request);
		return &filterhandler;
	}
	value = request->get_url(request);
	DROP(request);
	url = utf8(value);
	cef_string_userfree_free(value);
	parsed = g_uri_parse(url, G_URI_FLAGS_ENCODED, NULL);
	g_free(url);
	if (!parsed)
		return NULL;
	host = g_uri_get_host(parsed);
	modify = private || (!customagent && host && siteagent(host));
	while (blocked && host && *host) {
		if (g_hash_table_contains(blocked, host)) {
			*disable = 1;
			break;
		}
		host = strchr(host, '.');
		if (host)
			host++;
	}
	g_uri_unref(parsed);
	return modify && !*disable ? &filterhandler : NULL;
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
	if (!strcmp(t->url, "about:blank"))
		blank(frame);
	parsed = g_uri_parse(t->url, G_URI_FLAGS_ENCODED, NULL);
	if (!parsed)
		goto done;
	host = g_uri_get_host(parsed);
	if (host && (!strcmp(g_uri_get_scheme(parsed), "https") ||
	    !strcmp(g_uri_get_scheme(parsed), "http"))) {
		if (private) {
			if (styles && sheet)
				runjs(frame, sheet);
			goto done;
		}
		if (statuscode >= 200 && statuscode < 400)
			history(t);
		inject(frame, scriptfile, 0);
		if (styles && sheet)
			runjs(frame, sheet);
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
			if (!strcmp(host, "www.youtube.com") ||
			    !strcmp(host, "youtube.com")) {
				path = g_build_filename(g_get_user_data_dir(),
				    "qutebrowser", "greasemonkey",
				    "youtube-minimal.user.js", NULL);
				inject(frame, path, 0);
				g_free(path);
			}
		}
	}
	g_uri_unref(parsed);
done:
	DROP(frame);
}

static void
option(cef_command_line_t *cmd, const char *name, const char *value)
{
	cef_string_t k, v;

	k = utf16(name);
	if (value) {
		v = utf16(value);
		cmd->append_switch_with_value(cmd, &k, &v);
		cef_string_clear(&v);
	} else {
		cmd->append_switch(cmd, &k);
	}
	cef_string_clear(&k);
}

static void
switches(cef_app_t *self, const cef_string_t *type, cef_command_line_t *cmd)
{
	if (type && type->length)
		goto done;
	if (!diskcache || private)
		option(cmd, "disable-http-cache", NULL);
	if (!private) {
		if (addonpaths)
			option(cmd, "load-extension", addonpaths);
		goto done;
	}
	option(cmd, "disable-background-networking", NULL);
	option(cmd, "disable-component-update", NULL);
	option(cmd, "disable-extensions", NULL);
	option(cmd, "disable-sync", NULL);
	option(cmd, "disable-notifications", NULL);
	option(cmd, "disable-geolocation", NULL);
	option(cmd, "disable-quic", NULL);
	option(cmd, "dns-prefetch-disable", NULL);
	option(cmd, "force-webrtc-ip-handling-policy",
	    "disable_non_proxied_udp");
	option(cmd, "lang", "en-US");
	if (proxied) {
		option(cmd, "proxy-server", private == TOR ?
		    "socks5://127.0.0.1:9052" : "http://127.0.0.1:4444");
		option(cmd, "proxy-bypass-list", "<-loopback>");
		option(cmd, "host-resolver-rules",
		    "MAP * ~NOTFOUND, EXCLUDE 127.0.0.1");
		option(cmd, "disable-remote-fonts", NULL);
	}
done:
	DROP(cmd);
}

static int
removefile(const char *path, const struct stat *st, int type, struct FTW *ftw)
{
	return remove(path);
}

static void
cleanup(void)
{
	if (nftw(temporary, removefile, 16, FTW_DEPTH | FTW_PHYS) < 0)
		warn("cannot remove %s", temporary);
}

static void
startproxy(void)
{
	GSubprocess *p;
	char *conf, *dir, *arg;
	int flags;

	flags = G_SUBPROCESS_FLAGS_STDOUT_SILENCE |
	    G_SUBPROCESS_FLAGS_STDERR_SILENCE;
	if (private == TOR) {
		conf = g_build_filename(g_get_user_config_dir(), "tor",
		    "qutebrowser.torrc", NULL);
		p = g_subprocess_new(flags, NULL, "tor", "-f", conf, NULL);
	} else {
		conf = g_build_filename(g_get_user_config_dir(), "i2pd",
		    "qutebrowser.conf", NULL);
		dir = g_build_filename(g_get_user_data_dir(), "i2pd-qutebrowser",
		    NULL);
		arg = g_strconcat("--conf=", conf, NULL);
		p = g_subprocess_new(flags, NULL, "i2pd", arg,
		    "--datadir", dir, NULL);
		g_free(arg);
		g_free(dir);
	}
	g_free(conf);
	if (p)
		g_object_unref(p);
	else
		warnx("could not start the proxy; direct fallback disabled");
}

static void
isolated(cef_settings_t *settings)
{
	char *path, *fonts, *source;
	const char *prefs;

	proxied = private == TOR || private == I2P;
	if (!g_mkdtemp(temporary))
		err(1, "cannot create temporary Surf profile");
	atexit(cleanup);
	if (proxied) {
		startproxy();
		g_setenv("TZ", "Atlantic/Reykjavik", TRUE);
		g_setenv("LANG", "en_US.UTF-8", TRUE);
		cef_string_clear(&settings->user_agent);
		settings->user_agent = utf16("Mozilla/5.0 (X11; Linux x86_64; "
		    "rv:140.0) Gecko/20100101 Firefox/140.0");
		settings->accept_language_list = utf16("en-US,en");
	}
	path = g_build_filename(g_get_user_config_dir(), "qutebrowser",
	    "tor-fonts.conf", NULL);
	fonts = g_build_filename(g_get_home_dir(), ".local/share/torbrowser/"
	    "tbb/x86_64/tor-browser/Browser/fonts", NULL);
	if (g_file_test(fonts, G_FILE_TEST_IS_DIR) &&
	    g_file_test(path, G_FILE_TEST_IS_REGULAR))
		g_setenv("FONTCONFIG_FILE", path, TRUE);
	g_free(fonts);
	g_free(path);
	path = g_build_filename(g_get_user_config_dir(), "qutebrowser",
	    "harden.js", NULL);
	if (g_file_get_contents(path, &source, NULL, NULL)) {
		harden = g_strconcat("(()=>{const TOR=", proxied ? "true;" :
		    "false;", source, "\n})()", NULL);
		g_free(source);
	}
	g_free(path);
	settings->root_cache_path = utf16(temporary);
	/* CEF requires a profile for default content settings.
	 * Keep proxy profiles and their JavaScript rules on tmpfs. */
	if (proxied)
		settings->cache_path = utf16(temporary);
	settings->log_severity = LOGSEVERITY_DISABLE;
	path = g_build_filename(temporary, "Default", NULL);
	if (g_mkdir_with_parents(path, 0700) < 0)
		err(1, "cannot create temporary profile");
	g_free(path);
	path = g_build_filename(temporary, "Default", "Preferences", NULL);
	prefs = proxied ?
	    "{\"profile\":{\"cookie_controls_mode\":1,"
	    "\"default_content_setting_values\":{\"javascript\":2}}}" :
	    "{\"profile\":{\"cookie_controls_mode\":1}}";
	if (!g_file_set_contents(path, prefs, -1, NULL))
		errx(1, "cannot initialize private preferences");
	g_free(path);
	forced = showstatus = 1;
}

static void
openwindow(const char *mode, const char *text)
{
	GSubprocess *p;
	char *url;

	url = resolve(text);
	if (!g_str_has_prefix(url, "https://") &&
	    !g_str_has_prefix(url, "http://") && strcmp(url, "about:blank")) {
		message("Expected a web address or search");
		g_free(url);
		return;
	}
	p = executable ? g_subprocess_new(G_SUBPROCESS_FLAGS_NONE, NULL,
	    executable, "-P", mode, "--", url, NULL) : NULL;
	if (p)
		g_object_unref(p);
	else
		message("Cannot start private Surf");
	g_free(url);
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

/* Surf restores tabs itself. Keep CEF's cookie policy for the next
 * start without also restoring Chromium windows on this launch. */
static void
chromerestore(int restore)
{
	cef_request_context_t *ctx;
	cef_preference_manager_t *prefs;
	cef_string_t key, error = { 0 };
	cef_value_t *value;

	if (private)
		return;
	ctx = cef_request_context_get_global_context();
	prefs = &ctx->base;
	key = utf16("session.restore_on_startup");
	value = cef_value_create();
	value->set_int(value, restore ? 1 : 5);
	if (!prefs->set_preference(prefs, &key, value, &error))
		warnx("cannot set Chromium session restore");
	cef_string_clear(&error);
	cef_string_clear(&key);
	DROP(prefs);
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
	const char *hash, *state;
	char *dir, *end, flags[5];
	double zoom;
	int c, code, printid = 0, full = 0, firsturi;

	hash = cef_api_hash(CEF_API_VERSION, 0);
	if (!hash || strcmp(hash, CEF_API_HASH_PLATFORM))
		errx(1, "CEF API mismatch");
	app.on_before_command_line_processing = switches;
	app.get_browser_process_handler = getprocess;
	process.on_already_running_app_relaunch = relaunch;
	process.get_default_client = defaultclient;
	auxiliary.get_life_span_handler = getauxlife;
	auxiliary.get_request_handler = getauxrequest;
	auxlife.on_after_created = auxcreated;
	auxlife.on_before_close = auxclosed;
	auxrequest.on_before_browse = auxbrowse;
	code = cef_execute_process(&args, &app, NULL);
	if (code >= 0)
		_exit(code);
	/* Save the path before an update replaces the running inode. */
	executable = g_file_read_link("/proc/self/exe", NULL);
	/* Chromium may rewrite the process title and the argument buffer. */
	argv = g_strdupv(argv);
	while ((c = getopt(argc, argv, "C:dDe:fFiIkKmMnNP:r:sSu:vwz:")) != -1) {
		switch (c) {
		case 'P':
			if (!strcmp(optarg, "tor"))
				private = TOR;
			else if (!strcmp(optarg, "i2p"))
				private = I2P;
			else if (!strcmp(optarg, "incog"))
				private = INCOG;
			else
				errx(1, "expected incog, tor or i2p");
			break;
		case 'C': stylefile = optarg; break;
		case 'd': case 'D': diskcache = c == 'D'; break;
		case 'k': case 'K': kiosk = c == 'K'; break;
		case 'm': case 'M': styles = c == 'M'; break;
		case 'n': case 'N': inspector = c == 'N'; break;
		case 'r': scriptfile = optarg; break;
		case 'u':
			customagent = 1;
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
			errx(1, "usage: surf [-dDfFiIkKmMnNsSvw] [-e xid] [-P incog|tor|i2p] "
			    "[-C css] [-r script] [-u agent] [-z zoom] [uri]");
		}
	}
	firsturi = optind;
	showtabs = !kiosk;
	state = getenv("SURF_RESTART");
	if (!private && state && strlen(state) == 4) {
		showtabs = state[0] == '1';
		showstatus = state[1] == '1';
		forced = state[2] == '1';
		full = state[3] == '1';
	}
	unsetenv("SURF_RESTART");
	dir = g_build_filename(g_get_user_config_dir(), "surf", NULL);
	if (!private && g_mkdir_with_parents(dir, 0700) < 0)
		err(1, "%s", dir);
	historyfile = g_build_filename(dir, "history.txt", NULL);
	cmdfile = g_build_filename(dir, "cmd-history", NULL);
	if (!scriptfile)
		scriptfile = g_build_filename(dir, "script.js", NULL);
	g_free(dir);
	settings.size = sizeof(settings);
	if (private) {
		isolated(&settings);
	} else {
		dir = g_build_filename(g_get_user_data_dir(), "surf", "cef", NULL);
		settings.root_cache_path = utf16(dir);
		settings.cache_path = utf16(dir);
		settings.persist_session_cookies = 1;
		settings.log_severity = LOGSEVERITY_WARNING;
		g_free(dir);
	}
	settings.resources_dir_path = utf16(CEFLIB);
	settings.locales_dir_path = utf16(CEFLIB "/locales");
	if (!private)
		addonpaths = extswitch();
	if (!cef_initialize(&args, &settings, &app, NULL)) {
		code = cef_get_exit_code();
		return code == CEF_RESULT_CODE_NORMAL_EXIT_PROCESS_NOTIFIED ? 0 : code;
	}
	cef_string_clear(&settings.user_agent);
	cef_string_clear(&settings.accept_language_list);
	chromerestore(0);
	cef_string_clear(&settings.root_cache_path);
	cef_string_clear(&settings.cache_path);
	cef_string_clear(&settings.resources_dir_path);
	cef_string_clear(&settings.locales_dir_path);
	if (proxied) {
		cef_request_context_t *ctx;
		int setting;

		ctx = cef_request_context_get_global_context();
		setting = ctx->get_content_setting(ctx, NULL, NULL,
		    CEF_CONTENT_SETTING_TYPE_JAVASCRIPT);
		DROP(&ctx->base);
		if (setting != CEF_CONTENT_SETTING_VALUE_BLOCK) {
			cef_shutdown();
			errx(1, "cannot verify proxy profile JavaScript policy");
		}
	}
	if (!proxied) {
		blockfile(g_build_filename(g_get_user_config_dir(), "surf",
		    "adblock", NULL));
		blockfile(g_build_filename(g_get_user_data_dir(), "qutebrowser",
		    "blocked-hosts", NULL));
	}
	g_set_prgname("surf");
	gtk_init(NULL, NULL);
	window(embed);
	commandfile(0);
	if (printid) {
		printf("%lu\n", xid);
		fflush(stdout);
	}
	if (private)
		gtk_widget_show(status);
	if (full)
		gtk_window_fullscreen(GTK_WINDOW(win));
	client.get_life_span_handler = getlife;
	client.get_load_handler = getloads;
	loads.on_load_end = loaded;
	client.get_request_handler = getrequests;
	requests.get_resource_request_handler = resource;
	client.get_display_handler = getscreen;
	client.get_keyboard_handler = getkeyboard;
	client.get_focus_handler = getfocushandler;
	focushandler.on_set_focus = setfocus;
	client.get_download_handler = getdownloads;
	life.on_before_close = closed;
	life.on_before_popup = popup;
	screen.on_address_change = address;
	screen.on_title_change = titlechanged;
	screen.on_auto_resize = panelresize;
	screen.on_favicon_urlchange = favicon;
	client.get_input_handler = getmouse;
	mouse.on_pre_mouse_event = pageclick;
	panelclient.get_display_handler = getscreen;
	panelclient.get_life_span_handler = getlife;
	panelclient.get_keyboard_handler = getkeyboard;
	keyboard.on_pre_key_event = keyevent;
	downloads.on_before_download = download;
	observer.on_dev_tools_method_result = hintresult;
	if (firsturi == argc)
		session(0);
	if (!cur)
		load(argv[firsturi], 1);
	cef_run_message_loop();
	stopbuttons();
	chromerestore(1);
	restorejs();
	cef_shutdown();
	if (restarting) {
		full = gdk_window_get_state(gtk_widget_get_window(win)) &
		    GDK_WINDOW_STATE_FULLSCREEN;
		g_snprintf(flags, sizeof(flags), "%d%d%d%d", !!showtabs,
		    !!showstatus, !!forced, !!full);
		if (setenv("SURF_RESTART", flags, 1) < 0)
			warn("cannot preserve window settings");
		/* Chromium leaves resource files and event pipes open. */
		if (g_fdwalk_set_cloexec(3) < 0)
			err(1, "cannot prepare Surf restart");
		/* Leave out the start URL so Surf restores the session. */
		argv[firsturi] = NULL;
		execv(executable, argv);
		err(1, "cannot restart %s", executable);
	}
	g_free(executable);
	g_free(addonpaths);
	g_strfreev(argv);
	if (blocked)
		g_hash_table_unref(blocked);
	return 0;
}
