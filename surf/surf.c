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
#include <sys/stat.h>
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
	Surf *owner;
	cef_browser_t *browser;
	cef_browser_host_t *host;
	cef_window_t *window;
	int id;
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
	int metrics;
	int marks;
	int mode;
	int closing;
	int pinned;
	unsigned int serial;
} Tab;

struct Surf {
	GtkWidget *win;
	GtkWidget *stack;
	GtkWidget *bar;
	GtkWidget *entry;
	GtkWidget *status;
	GtkWidget *tabs;
	GtkWidget *menu;
	GtkWidget *list;
	GtkWidget *context;
	GtkWidget *keyhint;
	unsigned int keytimer;
	GtkWidget *scrollbar;
	GtkAdjustment *scroll;
	const char *heading;
	char **words;
	GtkWidget *strip;
	GtkWidget *pagesbox;
	int number;
	Window xid;
	GList *pages;
	GList *cursor;
	Tab *cur;
	Tab *previous;
	GList *trail;
	GList *position;
	Tab *dragtab;
	GHashTable *installed;
	GArray *choices;
	GArray *history;
	char *lastfind;
	char *lastclosed;
	char *theme;
	char *sheet;
	char *draft;
	char *killbuf;
	char *prefix;
	char *filter;
	char chord[8];
	unsigned int timeout;
	unsigned int generation;
	unsigned int dragtimer;
	int closing;
	int column;
	int preferred;
	int kind;
	int selected;
	int cycling;
	int findforward;
	int insert;
	int hinting;
	int showstatus;
	int showtabs;
	int count;
	int passthrough;
	int styles;
	int forced;
	int dragstart;
	int dragoffset;
	int dragx;
	int stripwidth;
};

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
static void prompt(Surf *ui, const char *text);
static void starttab(Tab *t);
static void newtab(Surf *ui, const char *url, int background);
static void removetab(Tab *t);
static void selecttab(Surf *ui, Tab *tab);
static void closetab(Tab *t);
static void focus(Surf *ui);
static void hidepanel(void);
static void showpanel(Surf *ui, GtkWidget *button, const char *url);
static void queueopen(Surf *ui, char *url);
static void refresh(Surf *ui);
static const char *stripcolor(void);
static void paintmenu(Surf *ui);
static void endkeys(Surf *ui);
static void changed(GtkEntry *e, void *data);
static void find(Surf *ui, const char *text, int forward, int next);
static void checkpoint(void);
static void closeall(Surf *ui);
static void restorejs(void);
static void hint(Surf *ui, const char *mode, int key);

static Surf *window(Window embed);
static void finish(Surf *ui);
static GdkFilterReturn property(GdkXEvent *ev, GdkEvent *event, void *data);
static void closeone(Surf *ui);

static GList *windows;
static Surf *active, *panelowner;
enum { NORMAL, INCOG, TOR, I2P };
enum { ROW = 26, ICON = 16, MINWIDTH = 72, MAXWIDTH = 244 };
static const char *modes[] = { "", "INCOG", "TOR", "I2P" };
static int private, proxied;
static char temporary[] = "/dev/shm/surf-XXXXXX", *harden;
static void openwindow(Surf *ui, const char *mode, const char *text);
static int quitting, nojs, noimages, restarting;
static unsigned int savetimer;
static int restoring;
static char *sessionfile, *livefile;
static char *executable;
static Display *display;
static Atom uri, go, searchprop;
static char *scriptfile, *stylefile, *historyfile;
static int defstyles = 1, diskcache, inspector = 1, kiosk;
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
source(Surf *ui, void (*callback)(const char *, void *), void *data)
{
	cef_frame_t *frame;
	Source *s;

	frame = ui->cur->browser->get_main_frame(ui->cur->browser);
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
enum { AUTO = -1, LIGHT, DARK };
static int dark = AUTO, thememode = AUTO;
static char *modefile;

static void
runjs(cef_frame_t *frame, const char *js)
{
	cef_string_t code;

	code = utf16(js);
	frame->execute_java_script(frame, &code, NULL, 1);
	cef_string_clear(&code);
}

int
samestyle(Surf *ui, const char *name)
{
	return !g_strcmp0(name, ui->theme);
}

void
setstyle(Surf *ui, const char *name, const char *js)
{
	cef_frame_t *frame;
	GList *p;
	Tab *t;

	g_free(ui->theme);
	g_free(ui->sheet);
	ui->theme = *name ? g_strdup(name) : NULL;
	ui->sheet = *js ? g_strdup(js) : NULL;
	if (!ui->sheet)
		js = "document.adoptedStyleSheets="
		    "document.adoptedStyleSheets.filter(s=>!s.surfTheme)";
	for (p = ui->pages; p; p = p->next) {
		t = p->data;
		if (!t->browser || t->closing ||
		    (!g_str_has_prefix(t->url, "https://") &&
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
	int fmt, night;
	char *style;
	Atom type;
	GList *p, *q;
	Tab *t;

	night = private ? DARK : thememode;
	if (night == AUTO) {
		night = LIGHT;
		if (XGetWindowProperty(display, DefaultRootWindow(display),
		    appearance, 0, 16, False, AnyPropertyType, &type, &fmt,
		    &n, &left, &s) == Success && s && fmt == 8)
			night = !strcmp(g_strstrip((char *)s), "dark");
		if (s)
			XFree(s);
	}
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
	    "#keyhint {color: @ink; background: @panel; padding: 6px;"
	    "border-radius: 0 6px 0 0;}"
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
	    "#completion scrollbar, #completion trough {background:@panel;"
	    "border:0; padding:0; min-width:12px;}"
	    "#completion slider {background:@muted; border:0; margin:2px;"
	    "border-radius:0; min-width:8px; min-height:30px;}"
	    "entry, #context {border-top: 1px solid @edge; caret-color: @text;}"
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
		    "#completion {background:#101010; border-color:%s;}"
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
	for (q = windows; q; q = q->next) {
		Surf *ui = q->data;

		for (p = ui->pages; p; p = p->next) {
			t = p->data;
			if (!t->browser || t->closing)
				continue;
			media(t);
			if (!strcmp(t->url, "about:blank") &&
			    (frame = t->browser->get_main_frame(t->browser))) {
				blank(frame);
				DROP(frame);
			}
		}
		refresh(ui);
		paintmenu(ui);
	}
}

static int
readmode(const char *name)
{
	if (!strcmp(name, "light"))
		return LIGHT;
	if (!strcmp(name, "dark"))
		return DARK;
	return AUTO;
}

static void
setmode(Surf *ui, const char *arg)
{
	int next;

	if (!*arg || !strcmp(arg, "toggle"))
		arg = dark ? "light" : "dark";
	next = readmode(arg);
	if (next == AUTO && strcmp(arg, "auto")) {
		message(ui, "Expected :theme [toggle|light|dark|auto]");
		return;
	}
	if (!g_file_set_contents_full(modefile, arg, -1,
	    G_FILE_SET_CONTENTS_CONSISTENT, 0600, NULL)) {
		message(ui, "Cannot save theme state");
		return;
	}
	thememode = next;
	scheme();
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
watchtheme(Surf *ui)
{
	GdkWindow *root;

	gtk_widget_set_name(ui->menu, "completion");
	gtk_widget_set_name(ui->tabs, "tabs");
	gtk_widget_set_name(ui->status, "status");
	if (folio)
		return;
	folio = gtk_css_provider_new();
	gtk_style_context_add_provider_for_screen(gtk_widget_get_screen(ui->win),
	    GTK_STYLE_PROVIDER(folio), GTK_STYLE_PROVIDER_PRIORITY_APPLICATION);
	appearance = XInternAtom(display, "_SRS_APPEARANCE", False);
	root = gdk_get_default_root_window();
	gdk_window_set_events(root, gdk_window_get_events(root) |
	    GDK_PROPERTY_CHANGE_MASK);
	gdk_window_add_filter(root, appearancechange, NULL);
	scheme();
}

void
script(Surf *ui, const char *js)
{
	cef_string_t code;
	cef_frame_t *frame;

	if (!ui->cur ||
	    !(frame = ui->cur->browser->get_main_frame(ui->cur->browser)))
		return;
	code = utf16(js);
	frame->execute_java_script(frame, &code, NULL, 1);
	cef_string_clear(&code);
	DROP(frame);
}

static void
load(Surf *ui, const char *text, int tab)
{
	cef_string_t addr;
	cef_frame_t *frame;
	char *url;

	url = resolve(text);
	if (tab || !ui->cur) {
		newtab(ui, url, tab == 2);
	} else if ((frame =
	    ui->cur->browser->get_main_frame(ui->cur->browser))) {
		addr = utf16(url);
		frame->load_url(frame, &addr);
		cef_string_clear(&addr);
		DROP(frame);
	}
	g_free(url);
}

static Tab *
tabbyid(int id)
{
	GList *p, *q;
	Tab *t;

	for (q = windows; q; q = q->next) {
		Surf *owner = q->data;

		for (p = owner->pages; p; p = p->next) {
			t = p->data;
			if (t->browser && t->id == id)
				return t;
		}
	}
	return NULL;
}

static Tab *
lookup(cef_browser_t *browser)
{
	return tabbyid(browser->get_identifier(browser));
}

/* The tab strip and extension actions share one row. */
static char *addonpaths;
static cef_registration_t *installs, *pins;
static cef_preference_manager_t *addonprefs;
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
	if (!windows && !auxwindows)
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
			queueopen(panelowner ? panelowner : active, url);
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
	int w, h;
	size_t size;

	if (!image)
		return;
	t = tabbyid(request->browser);
	if (t && !t->closing && t->serial == request->serial) {
		bitmap = image->get_as_bitmap(image, 1, CEF_COLOR_TYPE_RGBA_8888,
		    CEF_ALPHA_TYPE_POSTMULTIPLIED, &w, &h);
		if (!bitmap)
			goto done;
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
	}
done:
	DROP(image);
}

static void
favicon(cef_display_handler_t *self, cef_browser_t *b, cef_string_list_t icons)
{
	Favicon *request;
	cef_string_t url = { 0 };
	Tab *t;

	t = lookup(b);
	if (t && !t->closing && !proxied && cef_string_list_size(icons) &&
	    cef_string_list_value(icons, 0, &url)) {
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
	Surf *ui = panelowner;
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
	panelowner = NULL;
	if (!ui->pages) {
		if (button && g_object_get_data(G_OBJECT(button), "owner") == ui)
			button = NULL;
		finish(ui);
		ui = NULL;
	}
	if (button && !quitting) {
		ui = g_object_get_data(G_OBJECT(button), "owner");
		a = g_object_get_data(G_OBJECT(button), "addon");
		if (ui->cur && ui->showtabs && !ui->closing)
			showpanel(ui, button, a->popup);
	} else if (ui && panelfocus && !quitting && ui == active &&
	    !gtk_widget_get_visible(ui->entry)) {
		focus(ui);
	}
	panelfocus = 0;
}

static void
placepanel(Surf *ui, int width, int height)
{
	int x, y, right, top, w, h;

	gdk_window_get_origin(gtk_widget_get_window(ui->win), &x, &y);
	w = gtk_widget_get_allocated_width(ui->win);
	h = gtk_widget_get_allocated_height(ui->win);
	gtk_widget_translate_coordinates(anchor, ui->win,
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
		placepanel(panelowner, size->width, size->height);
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
	Tab *t;

	if (event->type == CEF_MOUSE_EVENT_DOWN) {
		t = lookup(browser);
		if (t && !t->closing)
			active = t->owner;
		if (panelhost) {
			panelfocus = panelowner == active;
			hidepanel();
		}
	}
	DROP(browser);
	return 0;
}

static gboolean
blankclick(GtkWidget *w, GdkEventButton *ev, void *data)
{
	if (panelhost) {
		panelfocus = panelowner == data;
		hidepanel();
	}
	return FALSE;
}

static void
showpanel(Surf *ui, GtkWidget *button, const char *url)
{
	cef_browser_settings_t settings = { 0 };
	cef_window_info_t info = { 0 };
	cef_size_t min = { PANELMIN, 70 };
	cef_string_t addr;
	XWindowAttributes attrs;

	/* The popup resolves its active tab through Chromium, not GtkStack. */
	if (ui->cur->window)
		ui->cur->window->activate(ui->cur->window);
	panelowner = ui;
	anchor = button;
	measurewidth = g_object_get_data(G_OBJECT(button), "store") != NULL;
	panel = gtk_window_new(GTK_WINDOW_POPUP);
	gtk_window_set_transient_for(GTK_WINDOW(panel), GTK_WINDOW(ui->win));
	gtk_widget_set_visual(panel, gtk_widget_get_visual(ui->win));
	gtk_window_set_default_size(GTK_WINDOW(panel), 360, 480);
	gtk_widget_realize(panel);
	gtk_widget_add_events(panel, GDK_FOCUS_CHANGE_MASK);
	gdk_window_add_filter(gtk_widget_get_window(panel), panelout, NULL);
	placepanel(ui, 360, 480);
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
		panelowner = NULL;
		message(ui, "Cannot open extension popup");
		return;
	}
	panelhost = panelbrowser->get_host(panelbrowser);
	panelhost->set_auto_resize_enabled(panelhost, 1, &min, &panelmax);
	panelhost->set_focus(panelhost, 1);
}

static gboolean
addonpress(GtkWidget *button, GdkEventButton *ev, void *data)
{
	Surf *ui = g_object_get_data(G_OBJECT(button), "owner");
	Addon *a = data;

	if (ev->type != GDK_BUTTON_PRESS || !ui->cur || ui->cur->closing)
		return FALSE;
	active = ui;
	if (ev->button == 1 && a->popup && panelhost) {
		if (anchor != button)
			nextbutton = button;
		else
			panelfocus = 1;
		hidepanel();
		return TRUE;
	}
	if (ev->button == 1 && a->popup)
		showpanel(ui, button, a->popup);
	else if (ev->button == 1 || ev->button == 3)
		newtab(ui, a->options ? a->options : a->details, 0);
	else
		return FALSE;
	return TRUE;
}

static GtkWidget *
addbutton(Surf *ui, const char *path, const char *id)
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
	g_object_set_data(G_OBJECT(button), "owner", ui);
	gtk_widget_set_focus_on_click(button, FALSE);
	gtk_widget_set_name(button, "addon");
	gtk_widget_set_tooltip_text(button, a->name);
	gtk_container_add(GTK_CONTAINER(button), icon);
	g_object_set_data_full(G_OBJECT(button), "addon", a, addonfree);
	g_signal_connect(button, "button-press-event",
	    G_CALLBACK(addonpress), a);
	gtk_box_pack_start(GTK_BOX(ui->tabs), button, FALSE, FALSE, 0);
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
storebuttons(Surf *ui, cef_dictionary_value_t *settings, cef_list_value_t *list)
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
			if (ui->installed &&
			    !g_hash_table_contains(ui->installed, name) &&
			    list->set_string(list, list->get_size(list), &id))
				changed = 1;
			else
				g_clear_pointer(&path, g_free);
		}
		cef_string_clear(&id);
		button = ui->installed ?
		    g_hash_table_lookup(ui->installed, name) : NULL;
		if (path && button && !strcmp(path,
		    g_object_get_data(G_OBJECT(button), "store"))) {
			g_hash_table_steal_extended(ui->installed, name,
			    &old, NULL);
			g_free(old);
		} else {
			button = path ? addbutton(ui, path, name) : NULL;
		}
		g_hash_table_insert(buttons, name, button);
		g_free(path);
	}
	cef_string_list_free(keys);
	if (ui->installed)
		g_hash_table_unref(ui->installed);
	ui->installed = buttons;
	return changed;
}

static gboolean
syncbuttons(void *data)
{
	GList *p;
	cef_preference_manager_t *prefs = data;
	cef_dictionary_value_t *settings;
	cef_string_t key, pin, error = { 0 };
	cef_value_t *state, *value;
	cef_list_value_t *list;
	int changed = 0;

	addonidle = 0;
	if (quitting)
		return G_SOURCE_REMOVE;
	key = utf16("extensions.settings");
	pin = utf16("extensions.pinned_extensions");
	state = prefs->get_preference(prefs, &key);
	value = prefs->get_preference(prefs, &pin);
	settings = state ? state->get_dictionary(state) : NULL;
	list = value ? value->get_list(value) : NULL;
	if (settings && list) {
		for (p = windows; p; p = p->next)
			changed |= storebuttons(p->data, settings, list);
	}
	if (changed) {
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
addbuttons(Surf *ui)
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
			addbutton(ui, *p, NULL);
		g_strfreev(paths);
	}
	if (addonprefs) {
		if (addonidle)
			g_source_remove(addonidle);
		syncbuttons(addonprefs);
		return;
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
	Surf *ui = t->owner;
	GList *pos;
	const char *selected, *hover, *line, *ink, *name, *bg;
	int w, h, x, y, current, hot;

	w = gtk_widget_get_allocated_width(widget);
	h = gtk_widget_get_allocated_height(widget);
	current = t == ui->cur;
	hot = t->hover || current;
	pos = g_list_find(ui->pages, t);
	next = pos && pos->next ? pos->next->data : NULL;
	line = dark ? "#505053" : "#c9c9ca";
	hover = dark ? "#313135" : "#f2f2f3";
	selected = private ? (proxied ? "#2b1f38" : "#262626") :
	    dark ? "#39393b" : "#ffffff";
	ink = hot ? (dark ? "#f1f1f1" : "#3c4043") :
	    dark ? "#bbbbbc" : "#6e7074";

	bg = current ? selected : t->hover ? hover : stripcolor();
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
	} else if (!next || (next != ui->cur && !next->hover)) {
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
pincount(Surf *ui)
{
	GList *p;
	int n = 0;

	for (p = ui->pages; p; p = p->next)
		if (((Tab *)p->data)->pinned)
			n++;
	return n;
}

static void
movetab(Surf *ui, Tab *t, int pos)
{
	int pins, total;

	pins = pincount(ui);
	total = g_list_length(ui->pages);
	pos = t->pinned ? CLAMP(pos, 0, pins - 1) : CLAMP(pos, pins, total - 1);
	if (g_list_index(ui->pages, t) == pos)
		return;
	ui->pages = g_list_remove(ui->pages, t);
	ui->pages = g_list_insert(ui->pages, t, pos);
	gtk_box_reorder_child(GTK_BOX(ui->pagesbox), t->button, pos);
	gtk_widget_queue_draw(ui->pagesbox);
	checkpoint();
}

static void
enddrag(Surf *ui)
{
	if (ui->dragtimer)
		g_source_remove(ui->dragtimer);
	ui->dragtimer = 0;
	ui->dragtab = NULL;
}

/* Keep the grab point relative to the viewport as the button moves. */
static void
dragmove(Surf *ui)
{
	GtkAdjustment *adj;
	int width, x, base;

	adj = gtk_scrolled_window_get_hadjustment(
	    GTK_SCROLLED_WINDOW(ui->strip));
	width = gtk_widget_get_allocated_width(ui->dragtab->button);
	base = ui->dragtab->pinned ? 0 : pincount(ui);
	x = ui->dragx + gtk_adjustment_get_value(adj) - ui->dragoffset -
	    base * ROW;
	movetab(ui, ui->dragtab, base + (int)floor((double)x / width + .5));
}

static gboolean
dragscroll(void *data)
{
	Surf *ui = data;
	GtkAdjustment *adj;
	int offset, visible, limit, step = 0;

	if (!ui->dragtab || ui->dragtab->closing || !ui->showtabs) {
		ui->dragtimer = 0;
		ui->dragtab = NULL;
		return G_SOURCE_REMOVE;
	}
	adj = gtk_scrolled_window_get_hadjustment(
	    GTK_SCROLLED_WINDOW(ui->strip));
	visible = gtk_adjustment_get_page_size(adj);
	offset = gtk_adjustment_get_value(adj);
	limit = ui->dragtab->pinned ? pincount(ui) * ROW :
	    gtk_adjustment_get_upper(adj);
	if (ui->dragx <= 12 && offset > 0)
		step = -MIN(ROW, offset);
	else if (ui->dragx >= visible - 12 && offset + visible < limit)
		step = MIN(ROW, limit - offset - visible);
	if (step) {
		gtk_adjustment_set_value(adj, offset + step);
		dragmove(ui);
	}
	return G_SOURCE_CONTINUE;
}

static void
reveal(GtkWidget *widget, GtkAllocation *rect, void *data)
{
	Surf *ui = data;
	GtkAdjustment *adj;
	GtkAllocation bounds;

	if (!ui->cur || !ui->cur->button || !ui->showtabs || ui->dragtimer)
		return;
	adj = gtk_scrolled_window_get_hadjustment(
	    GTK_SCROLLED_WINDOW(ui->strip));
	gtk_widget_get_allocation(ui->cur->button, &bounds);
	gtk_adjustment_clamp_page(adj, bounds.x, bounds.x + bounds.width);
}

static Tab *
tabat(Surf *ui, int x, int y, int *left)
{
	GtkAllocation rect;
	GList *p;
	Tab *t, *hit = NULL;
	int over, close;

	for (p = ui->pages; p; p = p->next) {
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
			gtk_widget_queue_draw(ui->pagesbox);
		}
	}
	return hit;
}

static gboolean
tabevent(GtkWidget *widget, GdkEvent *ev, void *data)
{
	Surf *ui = data;
	GtkAdjustment *adj;
	Tab *t;
	double x, y;
	int left = 0;

	if (ev->type == GDK_GRAB_BROKEN || (ev->type == GDK_MOTION_NOTIFY &&
	    !(ev->motion.state & GDK_BUTTON1_MASK)))
		enddrag(ui);
	if (!gdk_event_get_coords(ev, &x, &y))
		return FALSE;
	if (ui->dragtab && (ev->type == GDK_MOTION_NOTIFY ||
	    (ev->type == GDK_BUTTON_RELEASE && ev->button.button == 1))) {
		if (ui->dragtimer || gtk_drag_check_threshold(widget,
		    ui->dragstart, 0, x, 0)) {
			ui->dragx = x;
			if (!ui->dragtimer && ev->type == GDK_MOTION_NOTIFY)
				ui->dragtimer = g_timeout_add(60,
				    dragscroll, ui);
			dragmove(ui);
		}
		if (ev->type == GDK_BUTTON_RELEASE) {
			enddrag(ui);
			reveal(NULL, NULL, ui);
		}
		return TRUE;
	}
	if (ev->type != GDK_BUTTON_PRESS && ev->type != GDK_ENTER_NOTIFY &&
	    ev->type != GDK_LEAVE_NOTIFY && ev->type != GDK_MOTION_NOTIFY)
		return FALSE;
	adj = gtk_scrolled_window_get_hadjustment(
	    GTK_SCROLLED_WINDOW(ui->strip));
	t = tabat(ui, x + gtk_adjustment_get_value(adj),
	    ev->type == GDK_LEAVE_NOTIFY ? -1 : y, &left);
	if (!t || ev->type != GDK_BUTTON_PRESS)
		return FALSE;
	active = ui;
	hidepanel();
	if (!t->pinned && (ev->button.button == 2 ||
	    (ev->button.button == 1 && t->hoverclose))) {
		if (ui->pages->next)
			closetab(t);
		else
			closeone(ui);
	} else if (ev->button.button == 1 && !t->closing) {
		ui->dragstart = x;
		ui->dragoffset = x + gtk_adjustment_get_value(adj) - left;
		selecttab(ui, t);
		ui->dragtab = t;
	}
	return TRUE;
}

static void
addtab(Surf *ui, Tab *t)
{
	t->button = gtk_drawing_area_new();
	gtk_box_pack_start(GTK_BOX(ui->pagesbox), t->button, FALSE, FALSE, 0);
	g_signal_connect(t->button, "draw", G_CALLBACK(drawtab), t);
	gtk_widget_show(t->button);
}

static gboolean
tablabels(void *data)
{
	Surf *ui = data;
	Tab *t;
	GList *p;
	int width, pins, normal;

	if (ui->closing)
		return G_SOURCE_REMOVE;
	pins = pincount(ui);
	normal = g_list_length(ui->pages) - pins;
	width = gtk_widget_get_allocated_width(ui->strip) - pins * ROW;
	width = CLAMP(width / MAX(1, normal), MINWIDTH, MAXWIDTH);
	for (p = ui->pages; p; p = p->next) {
		t = p->data;
		gtk_widget_set_size_request(t->button, t->pinned ? ROW : width,
		    ROW);
		gtk_widget_queue_draw(t->button);
	}
	reveal(NULL, NULL, ui);
	return G_SOURCE_REMOVE;
}

static void
stripresize(GtkWidget *widget, GtkAllocation *rect, void *data)
{
	Surf *ui = data;

	if (ui->stripwidth != rect->width) {
		ui->stripwidth = rect->width;
		g_idle_add_full(G_PRIORITY_DEFAULT_IDLE, tablabels,
		    g_rc_box_acquire(ui), g_rc_box_release);
	}
}

static void
topbar(Surf *ui, GtkWidget *box)
{
	GtkWidget *events;

	ui->tabs = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 0);
	gtk_box_pack_start(GTK_BOX(box), ui->tabs, FALSE, FALSE, 0);
	/* Keep one input window above the scrolling, moving tab cells. */
	events = gtk_event_box_new();
	gtk_event_box_set_above_child(GTK_EVENT_BOX(events), TRUE);
	gtk_widget_add_events(events, GDK_BUTTON_PRESS_MASK |
	    GDK_BUTTON_RELEASE_MASK | GDK_ENTER_NOTIFY_MASK |
	    GDK_LEAVE_NOTIFY_MASK | GDK_POINTER_MOTION_MASK);
	g_signal_connect(events, "event", G_CALLBACK(tabevent), ui);
	gtk_box_pack_start(GTK_BOX(ui->tabs), events, TRUE, TRUE, 0);
	ui->strip = gtk_scrolled_window_new(NULL, NULL);
	gtk_scrolled_window_set_policy(GTK_SCROLLED_WINDOW(ui->strip),
	    GTK_POLICY_EXTERNAL, GTK_POLICY_NEVER);
	gtk_container_add(GTK_CONTAINER(events), ui->strip);
	ui->pagesbox = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 0);
	gtk_container_add(GTK_CONTAINER(ui->strip), ui->pagesbox);
	g_signal_connect(ui->strip, "size-allocate",
	    G_CALLBACK(stripresize), ui);
	g_signal_connect(ui->pagesbox, "size-allocate", G_CALLBACK(reveal), ui);
	addbuttons(ui);
	gtk_widget_show_all(ui->tabs);
	gtk_widget_set_visible(ui->tabs, ui->showtabs);
}

static void
refresh(Surf *ui)
{
	char *title;

	if (!ui->cur || ui->closing)
		return;
	title = g_strdup_printf("%s%s%s - surf", modes[private],
	    private ? " " : "", *ui->cur->title ? ui->cur->title : ui->cur->url);
	gtk_window_set_title(GTK_WINDOW(ui->win), title);
	g_free(title);
	XChangeProperty(display, ui->xid, uri, XA_STRING, 8, PropModeReplace,
	    (unsigned char *)ui->cur->url, strlen(ui->cur->url));
	if (!ui->timeout) {
		gtk_widget_set_name(ui->status, ui->insert ? "insert" :
		    ui->passthrough ? "pass" : "status");
		title = g_strdup_printf("%s%s%s", modes[private],
		    private ? "  " : "", ui->passthrough ? "PASSTHROUGH" :
		    ui->insert ? "INSERT" : ui->cur->url);
		gtk_label_set_text(GTK_LABEL(ui->status), title);
		g_free(title);
		gtk_widget_set_visible(ui->status,
		    (ui->showstatus || ui->insert || ui->passthrough) &&
		    !gtk_widget_get_visible(ui->entry));
	}
	if (ui->showtabs)
		tablabels(ui);
}

static gboolean
dismiss(void *data)
{
	Surf *ui = data;

	ui->timeout = 0;
	refresh(ui);
	return G_SOURCE_REMOVE;
}

void
message(Surf *ui, const char *text)
{
	if (ui->closing)
		return;
	if (ui->timeout)
		g_source_remove(ui->timeout);
	gtk_widget_set_name(ui->status, "message");
	gtk_label_set_text(GTK_LABEL(ui->status), text);
	gtk_widget_show(ui->status);
	ui->timeout = g_timeout_add(2700, dismiss, ui);
}

static void
address(cef_display_handler_t *self, cef_browser_t *browser,
    cef_frame_t *frame, const cef_string_t *url)
{
	Surf *ui;
	Tab *t;

	t = frame->is_main(frame) ? lookup(browser) : NULL;
	DROP(frame);
	DROP(browser);
	if (!t)
		return;
	ui = t->owner;
	g_free(t->url);
	t->url = utf8(url);
	if (strcmp(t->url, "about:blank"))
		t->marks = 0;
	checkpoint();
	t->serial++;
	g_clear_object(&t->icon);
	if (t == ui->cur) {
		if (ui == panelowner)
			hidepanel();
		ui->generation++;
		ui->insert = ui->hinting = ui->count = 0;
		ui->chord[0] = 0;
		refresh(ui);
	} else {
		gtk_widget_queue_draw(t->button);
	}
}

static void
titlechanged(cef_display_handler_t *self, cef_browser_t *browser,
    const cef_string_t *title)
{
	Surf *ui;
	Tab *t;

	t = lookup(browser);
	DROP(browser);
	if (!t)
		return;
	ui = t->owner;
	g_free(t->title);
	t->title = utf8(title);
	if (t == ui->cur)
		refresh(ui);
	else
		gtk_widget_queue_draw(t->button);
}

static void
resize(GtkWidget *view, GtkAllocation *rect, Tab *t)
{
	if (t->host && !t->closing)
		XResizeWindow(display, t->host->get_window_handle(t->host),
		    rect->width, rect->height);
}

static void
focus(Surf *ui)
{
	if (!ui->cur || ui->cur->closing || ui->closing ||
	    gtk_widget_get_visible(ui->entry))
		return;
	gtk_widget_grab_focus(ui->cur->view);
	ui->cur->host->set_focus(ui->cur->host, 1);
	if (ui->cur->window)
		ui->cur->window->activate(ui->cur->window);
}

static void
selecttab(Surf *ui, Tab *t)
{
	if (!t || t->closing || ui->closing)
		return;
	if (!t->browser)
		starttab(t);
	enddrag(ui);
	endkeys(ui);
	hidepanel();
	if (ui->cur && ui->cur != t && !ui->cur->closing) {
		ui->cur->host->set_focus(ui->cur->host, 0);
		if (ui->cur->window)
			ui->cur->window->hide(ui->cur->window);
	}
	if (ui->cur && ui->cur != t && !ui->cur->closing)
		ui->previous = ui->cur;
	if (!ui->position || ui->position->data != t) {
		while (ui->position && ui->position->next)
			ui->trail = g_list_delete_link(ui->trail,
			    ui->position->next);
		ui->trail = g_list_append(ui->trail, t);
		ui->position = g_list_last(ui->trail);
		if (g_list_length(ui->trail) > 100)
			ui->trail = g_list_delete_link(ui->trail, ui->trail);
	}
	ui->generation++;
	ui->cur = t;
	checkpoint();
	ui->chord[0] = ui->count = ui->passthrough = 0;
	ui->insert = ui->hinting = 0;
	gtk_stack_set_visible_child(GTK_STACK(ui->stack), t->view);
	if (t->window) {
		XSync(display, False);
		t->window->show(t->window);
	}
	refresh(ui);
	focus(ui);
}

/* A restored tab can have a button before it needs a renderer. */
static Tab *
maketab(Surf *ui, const char *url, const char *title)
{
	Tab *t;

	t = g_new0(Tab, 1);
	t->owner = ui;
	t->url = g_strdup(url);
	t->title = g_strdup(title ? title : "");
	ui->pages = g_list_append(ui->pages, t);
	addtab(ui, t);
	return t;
}

static void
starttab(Tab *t)
{
	cef_browser_settings_t settings = { 0 };
	cef_window_info_t info = { 0 };
	cef_string_t addr;
	Surf *ui = t->owner;

	t->view = gtk_drawing_area_new();
	gtk_widget_set_visual(t->view, gtk_widget_get_visual(ui->win));
	gtk_widget_set_can_focus(t->view, TRUE);
	gtk_container_add(GTK_CONTAINER(ui->stack), t->view);
	gtk_widget_show(t->view);
	gtk_widget_realize(t->view);
	info.size = sizeof(info);
	info.runtime_style = private ? CEF_RUNTIME_STYLE_ALLOY :
	    CEF_RUNTIME_STYLE_CHROME;
	info.parent_window = GDK_WINDOW_XID(gtk_widget_get_window(t->view));
	info.bounds.width = gtk_widget_get_allocated_width(ui->stack);
	info.bounds.height = gtk_widget_get_allocated_height(ui->stack);
	settings.size = sizeof(settings);
	settings.javascript = nojs ? STATE_DISABLED : STATE_DEFAULT;
	if (private) {
		settings.webgl = STATE_DISABLED;
		settings.javascript_access_clipboard = STATE_DISABLED;
		if (proxied)
			settings.remote_fonts = STATE_DISABLED;
	}
	settings.image_loading = noimages ? STATE_DISABLED : STATE_DEFAULT;
	addr = utf16(t->url);
	XSync(display, False);
	t->browser = cef_browser_host_create_browser_sync(&info, &client,
	    &addr, &settings, NULL, NULL);
	cef_string_clear(&addr);
	if (!t->browser)
		errx(1, "cannot create CEF browser");
	t->id = t->browser->get_identifier(t->browser);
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
	if (ui->forced)
		emulate(t, "Emulation.setAutoDarkModeOverride",
		    "{\"enabled\":true}");
	if (initialzoom)
		t->host->set_zoom_level(t->host, initialzoom);
	XSync(cef_get_xdisplay(), False);
	g_signal_connect(t->view, "size-allocate", G_CALLBACK(resize), t);
}

static void
newtab(Surf *ui, const char *url, int background)
{
	Tab *t;

	if (quitting || ui->closing)
		return;
	t = maketab(ui, url, NULL);
	if (background && ui->cur) {
		starttab(t);
		checkpoint();
		if (t->window)
			t->window->hide(t->window);
		refresh(ui);
		focus(ui);
	} else {
		selecttab(ui, t);
	}
}

static void
closetab(Tab *t)
{
	if (t->closing)
		return;
	t->closing = 1;
	if (t->host)
		t->host->close_browser(t->host, 1);
	else
		removetab(t);
}

static void
closed(cef_life_span_handler_t *self, cef_browser_t *browser)
{
	Tab *t;

	if (panelbrowser && browser->get_identifier(browser) ==
	    panelbrowser->get_identifier(panelbrowser)) {
		DROP(browser);
		panelclosed();
		return;
	}
	t = lookup(browser);
	DROP(browser);
	if (t)
		removetab(t);
}

static void
removetab(Tab *t)
{
	Surf *ui = t->owner;
	GList *p;
	Tab *next;

	if (t == ui->dragtab)
		enddrag(ui);
	p = g_list_find(ui->pages, t);
	next = p->next ? p->next->data : p->prev ? p->prev->data : NULL;
	ui->pages = g_list_delete_link(ui->pages, p);
	checkpoint();
	if (ui->previous == t)
		ui->previous = NULL;
	if (ui->position && ui->position->data == t)
		ui->position = NULL;
	ui->trail = g_list_remove_all(ui->trail, t);
	if (ui->cur == t) {
		ui->cur = NULL;
		if (!ui->closing)
			selecttab(ui, next);
	}
	g_clear_object(&t->icon);
	gtk_widget_destroy(t->button);
	if (t->view)
		gtk_widget_destroy(t->view);
	if (t->registration)
		DROP(t->registration);
	if (t->window)
		DROP(&t->window->base.base);
	if (t->host)
		DROP(t->host);
	if (t->browser)
		DROP(t->browser);
	g_free(ui->lastclosed);
	ui->lastclosed = t->url;
	g_free(t->title);
	g_free(t);
	if (!ui->pages) {
		finish(ui);
	} else {
		refresh(ui);
		if (gtk_widget_get_visible(ui->entry) && ui->prefix &&
		    g_str_has_prefix(ui->prefix, ":tab-"))
			changed(GTK_ENTRY(ui->entry), ui);
	}
}

static void
tabpos(Surf *ui, const char *arg, int move)
{
	Tab *target;
	GList *p;
	char *end;
	int start, last, total, pos;
	gint64 n;

	total = g_list_length(ui->pages);
	pos = g_list_index(ui->pages, ui->cur);
	start = move && !ui->cur->pinned ? pincount(ui) : 0;
	last = move && ui->cur->pinned ? pincount(ui) - 1 : total - 1;
	if (!move && ui->position && (!strcmp(arg, "stack-prev") ||
	    !strcmp(arg, "stack-next"))) {
		p = !strcmp(arg, "stack-prev") ?
		    ui->position->prev : ui->position->next;
		if (p) {
			ui->position = p;
			selecttab(ui, p->data);
		}
		return;
	}
	if (!move && !strcmp(arg, "last")) {
		selecttab(ui, ui->previous);
		return;
	}
	if (!strcmp(arg, "+") || (!*arg && !move)) {
		n = pos == last ? start : pos + 1;
	} else if (!strcmp(arg, "-")) {
		n = pos == start ? last : pos - 1;
	} else if (!*arg || !strcmp(arg, "start")) {
		n = 0;
	} else if (!strcmp(arg, "end")) {
		n = total - 1;
	} else {
		n = g_ascii_strtoll(arg, &end, 10);
		if (*end || !n) {
			for (p = ui->pages; p && !move; p = p->next) {
				target = p->data;
				if (g_str_match_string(arg, target->title, TRUE)
				    || g_str_match_string(arg, target->url, TRUE)) {
					selecttab(ui, target);
					return;
				}
			}
			message(ui, "No matching tab");
			return;
		}
		n = n < 0 ? n + total : n - 1;
	}
	if (n < 0 || n >= total) {
		message(ui, "No such tab");
	} else if (move) {
		enddrag(ui);
		movetab(ui, ui->cur, n);
		refresh(ui);
	} else {
		target = g_list_nth_data(ui->pages, n);
		selecttab(ui, target == ui->cur && ui->previous ?
		    ui->previous : target);
	}
}

static Tab *
tabmatch(Surf *ui, const char *arg)
{
	GList *p, *q;
	Surf *w;
	Tab *t;
	char *end;
	gint64 id, index;

	id = g_ascii_strtoll(arg, &end, 10);
	if (*arg && !*end)
		return id > 0 && id <= g_list_length(ui->pages) ?
		    g_list_nth_data(ui->pages, id - 1) : NULL;
	if (end != arg && *end == '/') {
		index = g_ascii_strtoll(end + 1, &end, 10);
		for (q = windows; q; q = q->next) {
			w = q->data;
			if (!w->closing && id == w->number && !*end &&
			    index > 0 && index <= g_list_length(w->pages))
				return g_list_nth_data(w->pages, index - 1);
		}
		return NULL;
	}
	for (q = windows; q && *arg; q = q->next) {
		w = q->data;
		for (p = w->pages; p; p = p->next) {
			t = p->data;
			if (!t->closing && (g_str_match_string(arg, t->title,
			    TRUE) || g_str_match_string(arg, t->url, TRUE)))
				return t;
		}
	}
	return NULL;
}

static void
onlytab(Surf *ui)
{
	GList *p, *next;

	for (p = ui->pages; p; p = next) {
		next = p->next;
		if (p->data != ui->cur && !((Tab *)p->data)->pinned)
			closetab(p->data);
	}
}

static void
find(Surf *ui, const char *text, int forward, int next)
{
	cef_string_t term;

	if (!text || !*text) {
		ui->cur->host->stop_finding(ui->cur->host, 1);
		return;
	}
	if (!next) {
		g_free(ui->lastfind);
		ui->lastfind = g_strdup(text);
		ui->findforward = forward;
	}
	term = utf16(text);
	ui->cur->host->find(ui->cur->host, &term, forward, 0, next);
	cef_string_clear(&term);
}

enum { LINE = 21 };
enum { ENGINES, MARKS, BOOKS, HISTORY, FILES, TABS, COMMANDS, SPECIAL,
    IMPORTED };

typedef struct {
	char *name;
	char *value;
	char *detail;
	char *folded;
	int kind;
} Choice;

static void
freechoice(void *data)
{
	Choice *item = data;

	if (item->kind == IMPORTED)
		return;
	g_free(item->name);
	g_free(item->value);
	g_free(item->detail);
	g_free(item->folded);
}

static Choice *
choice(Surf *ui, int index)
{
	return &g_array_index(ui->choices, Choice, index);
}

static void
category(Surf *ui, int kind, const char *heading)
{
	ui->kind = kind;
	ui->heading = heading;
}

static int
matches(Surf *ui, const char *text)
{
	char *lower;
	int i;

	if (!*ui->filter)
		return 1;
	lower = g_utf8_casefold(text, -1);
	for (i = 0; ui->words[i]; i++)
		if (!strstr(lower, ui->words[i]))
			break;
	g_free(lower);
	return !ui->words[i];
}

static void
rowhead(Surf *ui)
{
	Choice item = { 0 };

	if (!ui->heading)
		return;
	item.kind = ui->kind;
	item.name = g_strdup(ui->heading);
	g_array_append_val(ui->choices, item);
	ui->heading = NULL;
	ui->preferred = ui->choices->len;
}

/* The first column is always the text inserted on completion. */
static void
row(Surf *ui, const char *name, const char *value, const char *detail)
{
	Choice item = { 0 };

	rowhead(ui);
	item.kind = ui->kind;
	item.name = g_strdup(name);
	item.value = g_strdup(value);
	item.detail = g_strdup(detail);
	if (*ui->filter && ui->kind != HISTORY &&
	    g_str_has_prefix(name, ui->filter)) {
		g_array_insert_val(ui->choices, ui->preferred, item);
		ui->preferred++;
	} else {
		g_array_append_val(ui->choices, item);
	}
}

static void
offer(void *data, const char *name, const char *value)
{
	Surf *ui = data;

	if (matches(ui, name) || matches(ui, value))
		row(ui, name, value, NULL);
}

static void
openmark(void *data, const char *name, const char *url)
{
	offer(data, url, name);
}

static void
menutext(Surf *ui, cairo_t *cr, PangoLayout *layout, const char *text,
    int left, int right, int y, int heading)
{
	PangoAttrList *attrs;
	PangoAttribute *a;
	GdkRGBA link;
	const char *p;
	size_t len;
	int i, height;

	if (!text || !*text || right - left < 12)
		return;
	attrs = pango_attr_list_new();
	if (heading) {
		a = pango_attr_weight_new(PANGO_WEIGHT_BOLD);
		pango_attr_list_insert(attrs, a);
	} else if (*ui->filter) {
		gdk_rgba_parse(&link, private ? "#7fb07f" :
		    dark ? "#91c8ff" : "#075eb5");
		for (i = 0; ui->words[i]; i++) {
			len = strlen(ui->words[i]);
			if (!len)
				continue;
			for (p = text; *p; p = g_utf8_next_char(p)) {
				if (g_ascii_strncasecmp(p, ui->words[i], len))
					continue;
				a = pango_attr_foreground_new(link.red * 65535,
				    link.green * 65535, link.blue * 65535);
				a->start_index = p - text;
				a->end_index = a->start_index + len;
				pango_attr_list_insert(attrs, a);
			}
		}
	}
	pango_layout_set_attributes(layout, attrs);
	pango_attr_list_unref(attrs);
	pango_layout_set_text(layout, text, -1);
	pango_layout_set_width(layout, (right - left - 10) * PANGO_SCALE);
	pango_layout_get_pixel_size(layout, NULL, &height);
	cairo_move_to(cr, left + 5, y + (LINE - height) / 2);
	pango_cairo_show_layout(cr, layout);
}

static gboolean
drawmenu(GtkWidget *widget, cairo_t *cr, void *data)
{
	Surf *ui = data;
	PangoLayout *layout;
	PangoFontDescription *font;
	const char *bg, *edge, *ink;
	Choice *c;
	int i, y, w, h, x, z, head, sel;

	w = gtk_widget_get_allocated_width(widget);
	h = gtk_widget_get_allocated_height(widget);
	layout = gtk_widget_create_pango_layout(widget, NULL);
	font = pango_font_description_from_string("monospace 13px");
	pango_layout_set_font_description(layout, font);
	pango_font_description_free(font);
	pango_layout_set_single_paragraph_mode(layout, TRUE);
	pango_layout_set_ellipsize(layout, PANGO_ELLIPSIZE_END);
	edge = private ? (proxied ? "#9b6fc0" : "#8a8a8a") :
	    dark ? "#5c5c5c" : "#cccccc";
	i = gtk_adjustment_get_value(ui->scroll);
	for (y = 0; y < h && i < (int)ui->choices->len; i++, y += LINE) {
		c = choice(ui, i);
		head = !c->value;
		sel = i == ui->selected;
		if (private) {
			bg = head || sel ? "#141414" :
			    i % 2 ? "#0c0c0c" : "#101010";
			ink = head ? "#7fb07f" : "#d0d0d0";
		} else {
			bg = i % 2 ? (dark ? "#161616" : "#ffffff") :
			    (dark ? "#1d1d1d" : "#fafafa");
			if (head)
				bg = dark ? "#262628" : "#f7f7f6";
			if (sel)
				bg = dark ? "#363636" : "#ececec";
			ink = dark ? (head ? "#e6e6e3" : "#f1f1f1") : "#191918";
		}
		paint(cr, bg);
		cairo_rectangle(cr, 0, y, w, LINE);
		cairo_fill(cr);
		if (head || sel) {
			paint(cr, edge);
			cairo_rectangle(cr, 0, y, w, 1);
			cairo_rectangle(cr, 0, y + LINE - 1, w, 1);
			cairo_fill(cr);
		}
		paint(cr, ink);
		x = w * ui->column / 100;
		z = !c->detail ? w : c->kind == COMMANDS ? w * 80 / 100 :
		    c->kind == TABS ? w * 46 / 100 :
		    w * 90 / 100;
		menutext(ui, cr, layout, c->name, 0,
		    head || c->kind == FILES ? w : x, y, head);
		menutext(ui, cr, layout, c->value, x, z, y, 0);
		menutext(ui, cr, layout, c->detail, z, w, y, 0);
	}
	g_object_unref(layout);
	return FALSE;
}

static int
menulines(Surf *ui)
{
	return MAX(1, gtk_widget_get_allocated_height(ui->win) / (2 * LINE));
}

static void
paintmenu(Surf *ui)
{
	int rows, first, n;

	if (!ui->choices || ui->closing)
		return;
	n = ui->choices->len;
	rows = menulines(ui);
	first = gtk_adjustment_get_value(ui->scroll);
	if (ui->selected <= 0)
		first = 0;
	else if (ui->selected <= first || !choice(ui, ui->selected - 1)->value)
		first = MAX(0, ui->selected - 1);
	else if (ui->selected >= first + rows)
		first = ui->selected - rows + 1;
	gtk_adjustment_configure(ui->scroll, first, 0, MAX(n, rows),
	    1, MAX(1, rows - 1), rows);
	gtk_widget_set_size_request(ui->menu, -1, rows * LINE);
	gtk_widget_set_visible(ui->scrollbar, n > rows);
	gtk_widget_queue_draw(ui->list);
	gtk_widget_set_visible(ui->menu, n && gtk_widget_get_visible(ui->entry));
}

static void
resizemenu(GtkWidget *widget, GtkAllocation *size, void *data)
{
	Surf *ui = data;

	if (gtk_widget_get_visible(ui->entry) &&
	    menulines(ui) != gtk_adjustment_get_page_size(ui->scroll))
		paintmenu(ui);
}

static gboolean
scrollmenu(GtkWidget *widget, GdkEventScroll *event, void *data)
{
	Surf *ui = data;
	double step;

	step = event->direction == GDK_SCROLL_SMOOTH ? event->delta_y :
	    event->direction == GDK_SCROLL_UP ? -1 : 1;
	gtk_adjustment_set_value(ui->scroll,
	    gtk_adjustment_get_value(ui->scroll) + step * 3);
	return TRUE;
}

static void
selectchoice(Surf *ui, int i)
{
	Choice *item;
	char *text;
	int single;

	if (i < 0 || i >= (int)ui->choices->len || !choice(ui, i)->value)
		return;
	ui->selected = i;
	item = choice(ui, i);
	single = ui->choices->len == 2;
	text = g_strconcat(ui->prefix, item->name,
	    single && item->kind == COMMANDS ? " " : "", NULL);
	ui->cycling = !(single && item->kind == COMMANDS);
	gtk_entry_set_text(GTK_ENTRY(ui->entry), text);
	gtk_editable_set_position(GTK_EDITABLE(ui->entry), -1);
	if (ui->cycling) {
		paintmenu(ui);
		if (single)
			gtk_widget_hide(ui->menu);
	}
	ui->cycling = 0;
	g_free(text);
}

static gboolean
clickmenu(GtkWidget *widget, GdkEventButton *ev, void *data)
{
	Surf *ui = data;
	int i;

	i = (int)gtk_adjustment_get_value(ui->scroll) + (int)ev->y / LINE;
	if (ev->button == 1)
		selectchoice(ui, i);
	return TRUE;
}

static void
stepmenu(Surf *ui, int dir, int group, int page)
{
	int n, i, j;

	n = ui->choices->len;
	if (!n)
		return;
	i = ui->selected;
	if (group) {
		if (i >= 0 && dir < 0)
			while (choice(ui, i)->value)
				i--;
		if (i < 0)
			i = dir > 0 ? n - 1 : 0;
		do {
			i = (i + dir + n) % n;
		} while (choice(ui, i)->value);
		i++;
	} else if (i < 0) {
		i = dir > 0 ? 1 : n - 1;
	} else {
		j = page ? MAX(1, menulines(ui) - 1) : 1;
		while (j--) {
			do {
				i = (i + dir + n) % n;
			} while (!choice(ui, i)->value);
			if (i == n - 1 || i == 1)
				break;
		}
	}
	selectchoice(ui, i);
}

/* Read the other browser's index off the GTK thread, once per snapshot. */
static GArray *visits;
static int reading;

static void
readhistory(GTask *task, void *obj, void *data, GCancellable *cancel)
{
	sqlite3_stmt *stmt;
	sqlite3 *db;
	GArray *items;
	Choice item = { 0 };
	const char *url, *title;
	char *joined;

	items = g_array_new(FALSE, FALSE, sizeof(Choice));
	g_array_set_clear_func(items, freechoice);
	if (sqlite3_open_v2(data, &db, SQLITE_OPEN_READONLY, NULL) != SQLITE_OK)
		goto done;
	if (sqlite3_prepare_v2(db, "SELECT url,title,"
	    "strftime('%Y-%m-%d %H:%M',last_atime,'unixepoch','localtime') "
	    "FROM CompletionHistory ORDER BY last_atime DESC",
	    -1, &stmt, NULL) != SQLITE_OK)
		goto done;
	while (sqlite3_step(stmt) == SQLITE_ROW) {
		url = (const char *)sqlite3_column_text(stmt, 0);
		title = (const char *)sqlite3_column_text(stmt, 1);
		if (!url || !title || !g_utf8_validate(url, -1, NULL) ||
		    !g_utf8_validate(title, -1, NULL) || strpbrk(url, "\r\n"))
			continue;
		if (!g_str_has_prefix(url, "https://") &&
		    !g_str_has_prefix(url, "http://"))
			continue;
		item.name = g_strdup(url);
		item.value = g_strdup(title);
		joined = g_strconcat(url, "\n", title, NULL);
		item.folded = g_utf8_casefold(joined, -1);
		g_free(joined);
		item.detail = g_strdup((const char *)
		    sqlite3_column_text(stmt, 2));
		g_array_append_val(items, item);
	}
	sqlite3_finalize(stmt);
done:
	sqlite3_close(db);
	g_task_return_pointer(task, items, (GDestroyNotify)g_array_unref);
}

static void
historyready(GObject *obj, GAsyncResult *result, void *data)
{
	GList *p;
	Surf *ui;

	reading = 0;
	g_clear_pointer(&visits, g_array_unref);
	visits = g_task_propagate_pointer(G_TASK(result), NULL);
	for (p = windows; p; p = p->next) {
		ui = p->data;
		if (!ui->closing && ui->selected < 0 &&
		    gtk_widget_get_visible(ui->entry))
			changed(GTK_ENTRY(ui->entry), ui);
	}
}

static void
qhistory(void)
{
	static struct timespec stamp;
	struct stat st;
	char *path;
	GTask *task;

	if (private || reading)
		return;
	path = g_build_filename(g_get_user_data_dir(), "qutebrowser",
	    "history.sqlite", NULL);
	if (stat(path, &st) < 0 || (visits && st.st_mtim.tv_sec == stamp.tv_sec
	    && st.st_mtim.tv_nsec == stamp.tv_nsec)) {
		g_free(path);
		return;
	}
	reading = 1;
	stamp = st.st_mtim;
	task = g_task_new(NULL, NULL, historyready, NULL);
	g_task_set_task_data(task, path, g_free);
	g_task_run_in_thread(task, readhistory);
	g_object_unref(task);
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

static int
visitmatch(Surf *ui, const char *folded)
{
	int i;

	for (i = 0; ui->words[i]; i++)
		if (!strstr(folded, ui->words[i]))
			return 0;
	return 1;
}

static void
recent(Surf *ui)
{
	FILE *fp;
	GHashTable *seen;
	Choice *item;
	char *buf, **lines, *title, *url, *folded;
	size_t n;
	int i;

	if (private)
		return;
	qhistory();
	category(ui, HISTORY, "History");
	seen = g_hash_table_new(g_str_hash, g_str_equal);
	if (!(fp = fopen(historyfile, "r")))
		goto imported;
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
		folded = g_utf8_casefold(url, -1);
		title = strchr(url, ' ');
		if (title)
			*title++ = '\0';
		lines[i][16] = '\0';
		if (visitmatch(ui, folded) &&
		    !g_hash_table_contains(seen, url)) {
			row(ui, url, title ? title : "", lines[i]);
			g_hash_table_add(seen,
			    choice(ui, ui->choices->len - 1)->name);
		}
		g_free(folded);
	}
	g_strfreev(lines);
	g_free(buf);
imported:
	/* CompletionHistory is keyed by URL. Borrow its strings until the
	 * menu changes, even if a newer snapshot arrives in another window. */
	if (visits)
		ui->history = g_array_ref(visits);
	for (i = 0; visits && i < (int)visits->len; i++) {
		Choice hit;

		item = &g_array_index(visits, Choice, i);
		if (!visitmatch(ui, item->folded) || (g_hash_table_size(seen) &&
		    g_hash_table_contains(seen, item->name)))
			continue;
		rowhead(ui);
		hit = *item;
		hit.kind = IMPORTED;
		g_array_append_val(ui->choices, hit);
	}
	g_hash_table_unref(seen);
}

static void
filelist(Surf *ui, const char *arg)
{
	GDir *dir;
	const char *name;
	char *path, *base, *file, *text;
	GList *paths = NULL, *p;
	int uri;

	uri = g_str_has_prefix(arg, "file:///");
	if (uri)
		path = g_filename_from_uri(arg, NULL, NULL);
	else if (g_str_has_prefix(arg, "~/"))
		path = g_strconcat(g_get_home_dir(), arg + 1, NULL);
	else if (*arg == '/')
		path = g_strdup(arg);
	else
		return;
	if (!path)
		return;
	base = strrchr(path, '/');
	*base++ = '\0';
	dir = g_dir_open(*path ? path : "/", 0, NULL);
	while (dir && (name = g_dir_read_name(dir))) {
		if (!g_str_has_prefix(name, base) || (*name == '.' && !*base) ||
		    !g_utf8_validate(name, -1, NULL))
			continue;
		file = g_strconcat(path, "/", name, NULL);
		if (uri)
			text = g_filename_to_uri(file, NULL, NULL);
		else if (*arg == '~')
			text = g_strconcat("~",
			    file + strlen(g_get_home_dir()), NULL);
		else
			text = g_strdup(file);
		g_free(file);
		if (text)
			paths = g_list_prepend(paths, text);
	}
	if (dir)
		g_dir_close(dir);
	g_free(path);
	category(ui, FILES, "Filesystem");
	paths = g_list_sort(paths, (GCompareFunc)g_strcmp0);
	for (p = paths; p; p = p->next)
		row(ui, p->data, "", NULL);
	g_list_free_full(paths, g_free);
}

static void
tablist(Surf *ui, int all)
{
	GList *p, *q;
	Surf *w;
	Tab *t;
	char index[32], heading[24];
	int i;

	ui->column = 6;
	for (q = windows; q; q = q->next) {
		w = q->data;
		if (w->closing || (!all && w != ui))
			continue;
		g_snprintf(heading, sizeof(heading), "%d", w->number);
		category(ui, TABS, all ? heading : "Tabs");
		for (p = w->pages, i = 1; p; p = p->next, i++) {
			t = p->data;
			if (all)
				g_snprintf(index, sizeof(index), "%d/%d",
				    w->number, i);
			else
				g_snprintf(index, sizeof(index), "%d", i);
			if (matches(ui, index) || matches(ui, t->title) ||
			    matches(ui, t->url))
				row(ui, index, t->url, t->title);
		}
	}
	if (!all) {
		category(ui, SPECIAL, "Special");
		offer(ui, "last", "Focus the last-focused tab");
		offer(ui, "stack-next", "Go forward through focused tabs");
		offer(ui, "stack-prev", "Go back through focused tabs");
	}
}

typedef struct {
	const char *name;
	GString *keys;
} Shortcuts;

static void
shortcut(void *data, const char *key, const char *cmd, int ctrl)
{
	Shortcuts *list = data;
	size_t len;

	if (*cmd == ':')
		cmd++;
	len = strlen(list->name);
	if (strncmp(list->name, cmd, len) || (cmd[len] && cmd[len] != ' '))
		return;
	if (list->keys->len)
		g_string_append(list->keys, ", ");
	if (ctrl)
		g_string_append_printf(list->keys, "<Ctrl-%s%s>",
		    g_ascii_isupper(*key) ? "Shift-" : "", key);
	else
		g_string_append(list->keys, key);
}

static void
suggest(Surf *ui)
{
	static const Key verbs[] = {
		{ "back", "Go back in the current tab" },
		{ "bookmark-add", "Bookmark this page" },
		{ "bookmark-list", "Show quickmarks and bookmarks" },
		{ "bookmark-load", "Open a bookmark" },
		{ "bottom", "Scroll to the bottom" },
		{ "close", "Close this window" },
		{ "darkmode", "Toggle forced dark mode on webpages" },
		{ "devtools", "Open developer tools" },
		{ "download", "Download the current URL" },
		{ "ext add", "Register an unpacked extension" },
		{ "ext disable", "Disable an extension at next launch" },
		{ "ext enable", "Enable an extension at next launch" },
		{ "ext list", "List extensions" },
		{ "ext remove", "Forget an extension" },
		{ "feeds", "Open feeds from this page" },
		{ "forward", "Go forward in the current tab" },
		{ "hint", "Follow a hint" },
		{ "history", "Browse history" },
		{ "home", "Open the default page" },
		{ "i2p", "Open an I2P window" },
		{ "images", "Toggle images on this site" },
		{ "incog", "Open a private window" },
		{ "insert", "Enter insert mode" },
		{ "inspector", "Open developer tools" },
		{ "js", "Toggle JavaScript for this site" },
		{ "json", "Format JSON" },
		{ "mpv", "Play the page in mpv" },
		{ "navigate", "Navigate up, backwards or forwards" },
		{ "open", "Open a URL or search" },
		{ "pass", "Fill from the password store" },
		{ "paste", "Open the clipboard" },
		{ "pin", "Run the pin userscript" },
		{ "pp", "Run the Proton Pass helper" },
		{ "print", "Print the current page" },
		{ "q", "Close this window" },
		{ "quickmark-del", "Remove a Surf quickmark" },
		{ "quickmark-load", "Open a quickmark" },
		{ "quickmark-save", "Save this page as a quickmark" },
		{ "quit", "Close this window" },
		{ "readability", "Toggle reader mode" },
		{ "reload", "Reload the current page" },
		{ "restart", "Restart Surf and restore tabs" },
		{ "rss", "Open RSS" },
		{ "search", "Search the current page" },
		{ "search-next", "Find the next match" },
		{ "search-prev", "Find the previous match" },
		{ "session-load", "Open saved tabs" },
		{ "session-save", "Save this session" },
		{ "status-toggle", "Toggle the status bar" },
		{ "stop", "Stop loading the page" },
		{ "style", "Apply a page stylesheet" },
		{ "style-toggle", "Toggle page styles" },
		{ "tab-clone", "Clone the current tab" },
		{ "tab-close", "Close the current tab" },
		{ "tab-focus", "Focus a tab in this window" },
		{ "tab-give", "Move the current URL to another window" },
		{ "tab-move", "Move a tab" },
		{ "tab-mute", "Mute or unmute the current tab" },
		{ "tab-next", "Focus the next tab" },
		{ "tab-only", "Close other unpinned tabs" },
		{ "tab-pin", "Pin or unpin the current tab" },
		{ "tab-prev", "Focus the previous tab" },
		{ "tab-select", "Select a tab across windows" },
		{ "tabnew", "Open a new tab" },
		{ "tabs-toggle", "Toggle the tab bar" },
		{ "theme", "Toggle the interface between light and dark" },
		{ "top", "Scroll to the top" },
		{ "tor", "Open a Tor window" },
		{ "undo", "Reopen a closed tab" },
		{ "view-source", "Show the page source" },
		{ "w", "Save the session" },
		{ "window", "Open a new window" },
		{ "wq", "Save and close this window" },
		{ "yank", "Copy the current URL" },
		{ "zoom", "Set the zoom level" },
		{ "zoom-in", "Increase zoom" },
		{ "zoom-out", "Decrease zoom" },
		{ "zotero", "Send this page to Zotero" },
	};
	size_t i;

	ui->column = 20;
	category(ui, COMMANDS, "Commands");
	for (i = 0; i < G_N_ELEMENTS(verbs); i++) {
		Shortcuts list;

		list.name = verbs[i].key;
		list.keys = g_string_new(NULL);
		keylist(shortcut, &list);
		if (matches(ui, list.name) || matches(ui, verbs[i].cmd) ||
		    matches(ui, list.keys->str))
			row(ui, list.name, verbs[i].cmd, list.keys->str);
		g_string_free(list.keys, TRUE);
	}
}

/* Consume only complete switches, leaving the typed command intact. */
enum { HERE, NEWTAB, BACKGROUND, NEWWINDOW, INCOGNITO };

static const char *
openargs(const char *s, int *where, int *related)
{
	size_t n;

	*where = HERE;
	*related = 0;
	while (*s == '-') {
		n = strcspn(s, " ");
#define FLAG(a,b) ((n == strlen(a) && !strncmp(s, a, n)) || \
    (n == strlen(b) && !strncmp(s, b, n)))
		if (FLAG("-t", "--tab"))
			*where = NEWTAB;
		else if (FLAG("-b", "--bg"))
			*where = BACKGROUND;
		else if (FLAG("-w", "--window"))
			*where = NEWWINDOW;
		else if (FLAG("-p", "--private"))
			*where = INCOGNITO;
		else if (FLAG("-r", "--related"))
			*related = 1;
		else if (n == 2 && s[1] == '-')
			return s + n + strspn(s + n, " ");
		else
			break;
#undef FLAG
		s += n + strspn(s + n, " ");
	}
	return s;
}

static void
openurl(Surf *ui, const char *text, int where, int related)
{
	Tab *old, *added;
	char *mark;
	int pos;

	if (where == INCOGNITO) {
		openwindow(ui, "incog", text);
		return;
	}
	if (where == NEWWINDOW) {
		if (private) {
			message(ui, "Unavailable in private windows");
			return;
		}
		ui = window(0);
		where = NEWTAB;
	}
	old = ui->cur;
	if (old && old->pinned && !where)
		where = NEWTAB;
	mark = private || !*text || strstr(text, "://") ? NULL : markget(text);
	load(ui, mark ? mark : text, where);
	g_free(mark);
	if (old && related && where) {
		pos = g_list_index(ui->pages, old) + 1;
		added = g_list_last(ui->pages)->data;
		movetab(ui, added, pos);
	}
}

static void
changed(GtkEntry *e, void *data)
{
	Surf *ui = data;
	const char *s, *arg, *space;
	char *lower, *verb;
	int where, related, open, quick, book;

	if (ui->cycling || ui->closing)
		return;
	g_array_set_size(ui->choices, 0);
	g_clear_pointer(&ui->history, g_array_unref);
	g_free(ui->filter);
	g_free(ui->prefix);
	g_strfreev(ui->words);
	ui->column = 40;
	ui->selected = -1;
	s = gtk_entry_get_text(e);
	space = strchr(s, ' ');
	verb = g_strndup(s, space ? (size_t)(space - s) : strlen(s));
	arg = space ? space + 1 : s + (*s != '\0');
	open = space && (!strcmp(verb, ":open") || !strcmp(verb, ":o") ||
	    !strcmp(verb, ":tabnew") || !strcmp(verb, ":window"));
	quick = space && (!strcmp(verb, ":quickmark-load") ||
	    !strcmp(verb, ":quickmark-del") || !strcmp(verb, ":go"));
	book = space && !strcmp(verb, ":bookmark-load");
	if (open || quick || book)
		arg = openargs(arg + strspn(arg, " "), &where, &related);
	if (space && !strcmp(verb, ":ext"))
		arg = s + 1;
	if (arg > s && !*arg && arg[-1] != ' ' && (open || quick || book))
		ui->prefix = g_strconcat(s, " ", NULL);
	else
		ui->prefix = g_strndup(s, arg - s);
	ui->filter = g_strdup(arg);
	lower = g_utf8_casefold(arg, -1);
	ui->words = g_strsplit_set(lower, " \t", -1);
	g_free(lower);

	if (open) {
		category(ui, ENGINES, "Search engines");
		enginelist(offer, ui);
		if (!private) {
			category(ui, MARKS, "Quickmarks");
			marklist(NULL, openmark, ui);
			category(ui, BOOKS, "Bookmarks");
			bookmarklist(NULL, offer, ui);
			recent(ui);
			filelist(ui, arg);
		}
	} else if (space && (!strcmp(verb, ":tab-focus") ||
	    !strcmp(verb, ":tab-select"))) {
		tablist(ui, !strcmp(verb, ":tab-select"));
	} else if (space && !strcmp(verb, ":tab-give")) {
		GList *p;
		char number[24];

		ui->column = 6;
		category(ui, SPECIAL, "Windows");
		for (p = windows; p; p = p->next) {
			Surf *w = p->data;

			if (w == ui || w->closing || !w->cur)
				continue;
			g_snprintf(number, sizeof(number), "%d", w->number);
			offer(ui, number, w->cur->title);
		}
	} else if (!private && (quick || book)) {
		ui->column = 30;
		if (quick) {
			category(ui, MARKS, "Quickmarks");
			marklist(NULL, offer, ui);
		} else {
			category(ui, BOOKS, "Bookmarks");
			bookmarklist(NULL, offer, ui);
		}
	} else if (space && !strcmp(verb, ":history")) {
		g_free(ui->prefix);
		ui->prefix = g_strdup(":open ");
		recent(ui);
	} else if (*s == ':' && (!space || !strcmp(verb, ":ext"))) {
		suggest(ui);
	} else if ((*s == '/' || *s == '?') && ui->cur) {
		find(ui, s + 1, *s == '/', 0);
	}
	g_free(verb);
	paintmenu(ui);
}

static int
setfocus(cef_focus_handler_t *self, cef_browser_t *browser,
    cef_focus_source_t reason)
{
	Tab *t;
	int deny;

	t = lookup(browser);
	deny = t && (gtk_widget_get_visible(t->owner->entry) ||
	    t != t->owner->cur);
	DROP(browser);
	return deny;
}

static gboolean
forwardkey(GtkWidget *widget, GdkEventKey *event, void *data)
{
	Surf *ui = data;

	gtk_widget_event(ui->entry, (GdkEvent *)event);
	return TRUE;
}

static gboolean
entryfocus(void *data)
{
	Surf *ui = data;

	if (!ui->closing && ui == active && ui->cur &&
	    gtk_widget_get_visible(ui->entry)) {
		gtk_entry_grab_focus_without_selecting(GTK_ENTRY(ui->entry));
		gdk_window_ensure_native(gtk_widget_get_window(ui->bar));
		XSetInputFocus(display,
		    GDK_WINDOW_XID(gtk_widget_get_window(ui->bar)),
		    RevertToParent, CurrentTime);
		XFlush(display);
	}
	return G_SOURCE_REMOVE;
}

/* Chromium can reclaim focus when a command opens a foreground tab. */
static void
gotfocus(cef_focus_handler_t *self, cef_browser_t *browser)
{
	Surf *ui;
	Tab *t;

	t = lookup(browser);
	DROP(browser);
	if (!t || t->closing)
		return;
	ui = t->owner;
	if (ui == active && t == ui->cur && gtk_widget_get_visible(ui->entry))
		g_idle_add_full(G_PRIORITY_DEFAULT_IDLE, entryfocus,
		    g_rc_box_acquire(ui), g_rc_box_release);
}

static char *cmdfile;
static GQueue commands = G_QUEUE_INIT;

static void
remember(const char *s)
{
	char *line;

	if (private || g_str_has_prefix(s, ":tor") ||
	    g_str_has_prefix(s, ":i2p") || g_str_has_prefix(s, ":incog") ||
	    g_str_has_prefix(s, ":open -p") || g_str_has_prefix(s, ":o -p") ||
	    strstr(s, " --private") || strstr(s, " -p "))
		return;
	if (!s[0] || !s[1] || !strchr(":/?", *s) ||
	    strpbrk(s, "\r\n") || !g_strcmp0(commands.tail ?
	    commands.tail->data : NULL, s))
		return;
	if (commands.length == 100) {
		GList *p;

		for (p = windows; p; p = p->next) {
			Surf *ui = p->data;

			if (ui->cursor == commands.head)
				ui->cursor = NULL;
		}
		g_free(g_queue_pop_head(&commands));
	}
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
recall(Surf *ui, int prev)
{
	GList *p;
	const char *s;

	if (!ui->cursor) {
		if (!prev)
			return;
		g_free(ui->draft);
		ui->draft = g_strdup(gtk_entry_get_text(GTK_ENTRY(ui->entry)));
	}
	p = !ui->cursor ? commands.tail :
	    prev ? ui->cursor->prev : ui->cursor->next;
	for (; p; p = prev ? p->prev : p->next) {
		s = p->data;
		if (g_str_has_prefix(s, ui->draft))
			break;
	}
	if (prev && !p)
		return;
	ui->cursor = p;
	gtk_entry_set_text(GTK_ENTRY(ui->entry), p ? p->data : ui->draft);
	gtk_editable_set_position(GTK_EDITABLE(ui->entry), -1);
}

static int
linekey(Surf *ui, GdkEventKey *ev)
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
	edit = GTK_EDITABLE(ui->entry);
	s = gtk_entry_get_text(GTK_ENTRY(ui->entry));
	pos = gtk_editable_get_position(edit);
	end = gtk_entry_get_text_length(GTK_ENTRY(ui->entry));
	start = *s && strchr(":/?", *s) ? 1 : 0;
	if (ctrl && key == GDK_KEY_question) {
		if (pos < end)
			gtk_editable_delete_text(edit, pos, pos + 1);
	} else if (ctrl && (key == GDK_KEY_p || key == GDK_KEY_n)) {
		recall(ui, key == GDK_KEY_p);
	} else if (ctrl && (key == GDK_KEY_a || key == GDK_KEY_e)) {
		gtk_editable_set_position(edit, key == GDK_KEY_a ? start : end);
	} else if (key == GDK_KEY_b || key == GDK_KEY_f) {
		step = alt ? GTK_MOVEMENT_WORDS : GTK_MOVEMENT_LOGICAL_POSITIONS;
		g_signal_emit_by_name(ui->entry, "move-cursor", step,
		    key == GDK_KEY_b ? -1 : 1, FALSE);
	} else if (ctrl && key == GDK_KEY_y && ui->killbuf) {
		gtk_editable_insert_text(edit, ui->killbuf, -1, &pos);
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
			g_free(ui->killbuf);
			ui->killbuf = gtk_editable_get_chars(edit, start, end);
			gtk_editable_delete_text(edit, start, end);
		}
	} else if (alt && (key == GDK_KEY_d || key == GDK_KEY_BackSpace)) {
		g_signal_emit_by_name(ui->entry, "delete-from-cursor",
		    GTK_DELETE_WORD_ENDS, key == GDK_KEY_d ? 1 : -1);
	} else {
		return 0;
	}
	return 1;
}

static void
promptstatus(Surf *ui, int percent)
{
	char pos[16], *text;

	if (percent <= 0)
		g_strlcpy(pos, "top", sizeof(pos));
	else if (percent >= 100)
		g_strlcpy(pos, "bot", sizeof(pos));
	else
		g_snprintf(pos, sizeof(pos), "%d%%", percent);
	text = g_strdup_printf("%s [%s] [%d/%d]", ui->cur->url, pos,
	    g_list_index(ui->pages, ui->cur) + 1, g_list_length(ui->pages));
	gtk_label_set_text(GTK_LABEL(ui->context), text);
	g_free(text);
}

static void
readposition(Tab *t)
{
	cef_string_t method;

	if (!t->registration)
		t->registration = t->host->add_dev_tools_message_observer(
		    t->host, &observer);
	method = utf16("Page.getLayoutMetrics");
	t->metrics = t->host->execute_dev_tools_method(t->host, 0,
	    &method, NULL);
	cef_string_clear(&method);
}

static double
dimension(cef_dictionary_value_t *dict, const char *field)
{
	cef_string_t key;
	double n;

	key = utf16(field);
	n = dict->get_type(dict, &key) == VTYPE_INT ?
	    dict->get_int(dict, &key) : dict->get_double(dict, &key);
	cef_string_clear(&key);
	return n;
}

static void
positionresult(Surf *ui, cef_dictionary_value_t *root)
{
	cef_dictionary_value_t *view, *page;
	cef_string_t key;
	double height, y;

	key = utf16("cssLayoutViewport");
	view = root->get_dictionary(root, &key);
	cef_string_clear(&key);
	key = utf16("cssContentSize");
	page = root->get_dictionary(root, &key);
	cef_string_clear(&key);
	if (view && page) {
		height = dimension(page, "height") -
		    dimension(view, "clientHeight");
		y = dimension(view, "pageY");
		promptstatus(ui, height > 0 ? round(100 * y / height) : 0);
	}
	if (view)
		DROP(view);
	if (page)
		DROP(page);
}

static void
prompt(Surf *ui, const char *text)
{
	char *line;

	ui->cursor = NULL;
	if (ui->timeout) {
		g_source_remove(ui->timeout);
		ui->timeout = 0;
	}
	ui->cur->host->set_focus(ui->cur->host, 0);
	gtk_widget_hide(ui->status);
	gtk_widget_show_all(ui->bar);
	gtk_entry_grab_focus_without_selecting(GTK_ENTRY(ui->entry));
	g_idle_add_full(G_PRIORITY_DEFAULT_IDLE, entryfocus,
	    g_rc_box_acquire(ui), g_rc_box_release);
	if (g_str_has_prefix(text, ":open-current")) {
		line = g_strconcat(":open", text + strlen(":open-current"),
		    " ", ui->cur->url, NULL);
	} else {
		line = g_strdup(text);
	}
	promptstatus(ui, 0);
	readposition(ui->cur);
	gtk_label_set_max_width_chars(GTK_LABEL(ui->context),
	    MAX(8, gtk_widget_get_allocated_width(ui->win) / 16));
	if (!strcmp(line, gtk_entry_get_text(GTK_ENTRY(ui->entry))))
		changed(GTK_ENTRY(ui->entry), ui);
	else
		gtk_entry_set_text(GTK_ENTRY(ui->entry), line);
	gtk_editable_set_position(GTK_EDITABLE(ui->entry), -1);
	g_free(line);
}

static void
deletechoice(Surf *ui)
{
	Choice *item;
	Tab *t;
	char *line;
	const char *key;
	int ok = 0;

	if (ui->selected < 0)
		return;
	item = choice(ui, ui->selected);
	if (item->kind == TABS) {
		t = tabmatch(ui, item->name);
		if (t && t->owner->pages->next)
			closetab(t);
		else if (t && t->owner != ui)
			closeone(t->owner);
		ok = 1;
	} else if (item->kind == MARKS) {
		key = ui->column == 40 ? item->value : item->name;
		ok = markset(key, NULL);
	} else if (item->kind == BOOKS) {
		ok = unbookmark(item->name);
	}
	if (!ok) {
		gtk_label_set_text(GTK_LABEL(ui->context),
		    "This completion is read-only");
		return;
	}
	line = g_strconcat(ui->prefix, ui->filter, NULL);
	if (!strcmp(gtk_entry_get_text(GTK_ENTRY(ui->entry)), line))
		changed(GTK_ENTRY(ui->entry), ui);
	else
		gtk_entry_set_text(GTK_ENTRY(ui->entry), line);
	gtk_editable_set_position(GTK_EDITABLE(ui->entry), -1);
	g_free(line);
}

static gboolean
editkey(GtkWidget *widget, GdkEventKey *event, void *data)
{
	Surf *ui = data;
	char *s;
	int dir, key, rapid;

	if (!gtk_widget_get_visible(ui->entry))
		return FALSE;
	if (linekey(ui, event))
		return TRUE;
	key = event->keyval;
	if (key == GDK_KEY_BackSpace &&
	    strlen(gtk_entry_get_text(GTK_ENTRY(ui->entry))) <= 1)
		key = GDK_KEY_Escape;
	if (((event->state & GDK_CONTROL_MASK) && key == GDK_KEY_d) ||
	    ((event->state & GDK_SHIFT_MASK) && key == GDK_KEY_Delete)) {
		deletechoice(ui);
		return TRUE;
	}
	if (event->state & GDK_CONTROL_MASK) {
		if ((key == GDK_KEY_c || key == GDK_KEY_C) &&
		    ui->selected >= 0) {
			GtkEditable *edit;
			char *selection = NULL;
			int start, end;

			edit = GTK_EDITABLE(ui->entry);
			if (gtk_editable_get_selection_bounds(edit,
			    &start, &end))
				selection = gtk_editable_get_chars(edit,
				    start, end);
			gtk_clipboard_set_text(gtk_clipboard_get(key == GDK_KEY_C ?
			    GDK_SELECTION_PRIMARY : GDK_SELECTION_CLIPBOARD),
			    selection ? selection :
			    choice(ui, ui->selected)->name, -1);
			g_free(selection);
			return TRUE;
		}
		if (key == GDK_KEY_bracketleft)
			key = GDK_KEY_Escape;
		else if (key == GDK_KEY_m || key == GDK_KEY_j)
			key = GDK_KEY_Return;
		else if (key == GDK_KEY_i)
			key = GDK_KEY_Tab;
	}
	if ((key == GDK_KEY_Up || key == GDK_KEY_Down) &&
	    (!ui->choices->len || ui->cursor ||
	    !strcmp(gtk_entry_get_text(GTK_ENTRY(ui->entry)), ":"))) {
		recall(ui, key == GDK_KEY_Up);
		return TRUE;
	}
	if (key == GDK_KEY_Page_Down || key == GDK_KEY_Page_Up ||
	    key == GDK_KEY_Tab || key == GDK_KEY_ISO_Left_Tab ||
	    key == GDK_KEY_Up || key == GDK_KEY_Down) {
		dir = key == GDK_KEY_Tab || key == GDK_KEY_Down ||
		    key == GDK_KEY_Page_Down ? 1 : -1;
		if (key == GDK_KEY_Tab && (event->state & GDK_SHIFT_MASK))
			dir = -1;
		stepmenu(ui, dir, (event->state & GDK_CONTROL_MASK) &&
		    (key == GDK_KEY_Tab || key == GDK_KEY_ISO_Left_Tab),
		    key == GDK_KEY_Page_Down || key == GDK_KEY_Page_Up);
		return TRUE;
	}
	if (key != GDK_KEY_Escape && key != GDK_KEY_Return &&
	    key != GDK_KEY_KP_Enter)
		return FALSE;
	rapid = (event->state & GDK_CONTROL_MASK) &&
	    (key == GDK_KEY_Return || key == GDK_KEY_KP_Enter);
	s = g_strdup(gtk_entry_get_text(GTK_ENTRY(ui->entry)));
	if (key != GDK_KEY_Escape)
		remember(s);
	if (rapid && *s == ':') {
		command(ui, s + 1);
		if (!ui->closing && ui->cur && ui == active) {
			ui->cur->host->set_focus(ui->cur->host, 0);
			promptstatus(ui, 0);
			readposition(ui->cur);
			g_idle_add_full(G_PRIORITY_DEFAULT_IDLE, entryfocus,
			    g_rc_box_acquire(ui), g_rc_box_release);
		}
		g_free(s);
		return TRUE;
	}
	gtk_widget_hide(ui->bar);
	gtk_widget_hide(ui->entry);
	gtk_widget_hide(ui->menu);
	g_array_set_size(ui->choices, 0);
	g_clear_pointer(&ui->history, g_array_unref);
	ui->selected = -1;
	focus(ui);
	refresh(ui);
	if (key == GDK_KEY_Escape) {
		if (*s == '/' || *s == '?')
			find(ui, NULL, 0, 0);
	} else if (*s == ':') {
		command(ui, s + 1);
	} else if (*s == '/' || *s == '?') {
		find(ui, s + 1, *s == '/', 0);
	} else if (*s) {
		load(ui, s, 0);
	}
	g_free(s);
	return TRUE;
}

static void
savetabs(Surf *ui, GString *buf)
{
	GList *p;
	Tab *t;
	const char *url;

	for (p = ui->pages; p; p = p->next) {
		t = p->data;
		if (t->closing || strpbrk(t->url, "\r\n"))
			continue;
		url = t->url;
		if (t->marks)
			url = t->marks == 2 ? "surf:bookmarks" :
			    "surf:quickmarks";
		if (t->pinned)
			g_string_append(buf, t == ui->cur ? "P\t" : "p\t");
		else if (t == ui->cur && p->next)
			g_string_append(buf, "a\t");
		g_string_append(buf, url);
		if (!t->pinned && t != ui->cur && *t->title &&
		    !strpbrk(t->title, "\t\r\n") && strcmp(url, t->title)) {
			g_string_append_c(buf, '\t');
			g_string_append(buf, t->title);
		}
		g_string_append_c(buf, '\n');
	}
}

static void
windowflags(Surf *ui, const char *flags)
{
	if (!flags || strlen(flags) != 4)
		return;
	ui->showtabs = flags[0] == '1';
	ui->showstatus = flags[1] == '1';
	ui->forced = flags[2] == '1';
	gtk_widget_set_visible(ui->tabs, ui->showtabs);
	if (flags[3] == '1')
		gtk_window_fullscreen(GTK_WINDOW(ui->win));
	else
		gtk_window_unfullscreen(GTK_WINDOW(ui->win));
}

/* Pinned pages can handle notifications immediately. Other restored
 * pages start on selection. Explicit background opens still load now. */
static void
restorewindow(Surf *ui, Tab *selected, Tab *last)
{
	GList *p;
	Tab *t;

	if (!last)
		return;
	if (!ui->cur && ui->pages->next) {
		p = g_list_find(ui->pages, last);
		ui->previous = selected && selected != last ? last :
		    p->prev ? p->prev->data : p->next->data;
		ui->trail = g_list_append(ui->trail, ui->previous);
		ui->position = ui->trail;
	}
	selecttab(ui, selected ? selected : last);
	for (p = ui->pages; p; p = p->next) {
		t = p->data;
		if (t->browser || !t->pinned)
			continue;
		starttab(t);
		if (t->window)
			t->window->hide(t->window);
	}
	focus(ui);
}

/* A window header separates groups of tabs. W marks the focused window.
 * Old sessions without headers or titles still load. */
static void
restoretabs(Surf *ui, char **lines)
{
	Surf *front = NULL;
	Tab *selected = NULL, *t = NULL;
	char *line, *title, *url;
	int i, flag;

	for (i = 0; (line = lines[i]); i++) {
		if (g_str_has_prefix(line, "w\t") ||
		    g_str_has_prefix(line, "W\t")) {
			restorewindow(ui, selected, t);
			selected = t = NULL;
			if (i && ui->pages && lines[i + 1] && *lines[i + 1])
				ui = window(0);
			if (*line == 'W')
				front = ui;
			windowflags(ui, line + 2);
			continue;
		}
		if (!*line)
			continue;
		flag = line[1] == '\t' && strchr("pPa", *line) ? *line : 0;
		if (flag)
			line += 2;
		title = strchr(line, '\t');
		if (title)
			*title++ = '\0';
		if (!strcmp(line, "surf:bookmarks") ||
		    !strcmp(line, "surf:quickmarks")) {
			t = maketab(ui, "about:blank", "Bookmarks");
			t->marks = !strcmp(line, "surf:bookmarks") ? 2 : 1;
		} else {
			url = resolve(line);
			t = maketab(ui, url, title);
			g_free(url);
		}
		if (flag == 'p' || flag == 'P') {
			t->pinned = 1;
			movetab(ui, t, pincount(ui) - 1);
		}
		if (flag == 'P' || flag == 'a')
			selected = t;
	}
	restorewindow(ui, selected, t);
	if (front) {
		active = front;
		gtk_window_present(GTK_WINDOW(front->win));
		focus(front);
	}
}

static void
loadsession(Surf *ui, int startup)
{
	char *data = NULL, **lines;

	if (private)
		return;
	if (startup && g_file_get_contents(livefile, &data, NULL, NULL) &&
	    !*data)
		g_clear_pointer(&data, g_free);
	if (!data && !g_file_get_contents(sessionfile, &data, NULL, NULL))
		return;
	lines = g_strsplit(data, "\n", -1);
	restoring = 1;
	restoretabs(ui, lines);
	restoring = 0;
	checkpoint();
	g_strfreev(lines);
	g_free(data);
}

static int
savesession(Surf *ui, int live)
{
	GString *buf;
	GList *p;
	Surf *w;
	int full, ok;

	if (private)
		return 0;
	buf = g_string_new(NULL);
	for (p = windows; p; p = p->next) {
		w = p->data;
		if (w->closing || !w->pages)
			continue;
		if (restarting || live) {
			full = gdk_window_get_state(gtk_widget_get_window(
			    w->win)) & GDK_WINDOW_STATE_FULLSCREEN;
			g_string_append_printf(buf, "%c\t%d%d%d%d\n",
			    w == ui ? 'W' : 'w', !!w->showtabs,
			    !!w->showstatus, !!w->forced, !!full);
		} else if (buf->len) {
			g_string_append(buf, "w\t\n");
		}
		savetabs(w, buf);
	}
	ok = buf->len && g_file_set_contents_full(live ? livefile :
	    sessionfile, buf->str, buf->len, G_FILE_SET_CONTENTS_CONSISTENT |
	    G_FILE_SET_CONTENTS_DURABLE, 0600, NULL);
	if (!ok && !live)
		message(ui, "Cannot save session");
	g_string_free(buf, TRUE);
	return ok;
}

/* Keep recovery separate so :session-load still reads the last :w. */
static gboolean
snapshot(void *data)
{
	savetimer = 0;
	if (!restoring && !quitting && active && !active->closing)
		savesession(active, 1);
	return G_SOURCE_REMOVE;
}

static void
checkpoint(void)
{
	if (!private && !restoring && !quitting && !savetimer)
		savetimer = g_timeout_add(500, snapshot, NULL);
}

/* Wait for Chromium to release every child window before destroying GTK. */
static void
finish(Surf *ui)
{
	ui->closing = 1;
	if (panelowner == ui) {
		hidepanel();
		return;
	}
	if (nextbutton && g_object_get_data(G_OBJECT(nextbutton), "owner") == ui)
		nextbutton = NULL;
	windows = g_list_remove(windows, ui);
	if (active == ui)
		active = windows ? windows->data : NULL;
	enddrag(ui);
	endkeys(ui);
	if (ui->keyhint)
		gtk_widget_destroy(ui->keyhint);
	if (ui->timeout)
		g_source_remove(ui->timeout);
	if (ui->installed)
		g_hash_table_unref(ui->installed);
	gdk_window_remove_filter(gtk_widget_get_window(ui->win), property, ui);
	gtk_widget_destroy(ui->win);
	g_array_unref(ui->choices);
	g_clear_pointer(&ui->history, g_array_unref);
	g_list_free(ui->trail);
	g_strfreev(ui->words);
	g_free(ui->prefix);
	g_free(ui->filter);
	g_free(ui->draft);
	g_free(ui->killbuf);
	g_free(ui->lastclosed);
	g_free(ui->lastfind);
	g_free(ui->theme);
	g_free(ui->sheet);
	g_rc_box_release(ui);
	if (!windows && !auxwindows)
		cef_quit_message_loop();
}

static void
closewindow(Surf *ui)
{
	GList *p, *next;

	ui->closing = 1;
	if (panelowner == ui)
		hidepanel();
	gtk_widget_hide(ui->win);
	for (p = ui->pages; p; p = next) {
		next = p->next;
		closetab(p->data);
	}
}

static void
closeone(Surf *ui)
{
	GList *p;
	Surf *other;

	if (ui->closing || quitting)
		return;
	for (p = windows; p; p = p->next) {
		other = p->data;
		if (other != ui && !other->closing) {
			if (active == ui)
				active = other;
			closewindow(ui);
			return;
		}
	}
	closeall(ui);
}

static void
closeall(Surf *ui)
{
	GList *p;

	if (quitting)
		return;
	if (savesession(ui, 0)) {
		unlink(livefile);
	} else if (restarting) {
		restarting = 0;
		return;
	}
	quitting = 1;
	if (savetimer)
		g_source_remove(savetimer);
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
	for (p = windows; p; p = p->next)
		if (!((Surf *)p->data)->closing)
			closewindow(p->data);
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
toggle(Surf *ui, int js)
{
	cef_request_context_t *ctx;
	cef_string_t url;
	cef_content_setting_types_t type;
	int block, old;
	GUri *parsed;
	char *origin, *msg;

	parsed = g_uri_parse(ui->cur->url, G_URI_FLAGS_ENCODED, NULL);
	if (!parsed || !g_uri_get_host(parsed) ||
	    (strcmp(g_uri_get_scheme(parsed), "https") &&
	    strcmp(g_uri_get_scheme(parsed), "http"))) {
		if (parsed)
			g_uri_unref(parsed);
		message(ui, "Open a website to change site settings");
		return;
	}
	origin = g_uri_join(G_URI_FLAGS_ENCODED, g_uri_get_scheme(parsed),
	    NULL, g_uri_get_host(parsed), g_uri_get_port(parsed), "/", NULL, NULL);
	g_uri_unref(parsed);
	ctx = ui->cur->host->get_request_context(ui->cur->host);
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
	message(ui, msg);
	g_free(msg);
	g_free(origin);
	ui->cur->browser->reload(ui->cur->browser);
}

static void
darkmode(Surf *ui)
{
	GList *p;
	Tab *t;

	ui->forced = !ui->forced;
	checkpoint();
	for (p = ui->pages; p; p = p->next) {
		t = p->data;
		if (t->browser && !t->closing)
			emulate(t, "Emulation.setAutoDarkModeOverride",
			    ui->forced ? "{\"enabled\":true}" : "{}");
	}
}

typedef struct {
	Surf *owner;
	int tab;
} Paste;

static void
pasted(GtkClipboard *cb, const char *text, void *data)
{
	Paste *paste = data;
	Surf *ui = paste->owner;

	if (text && !ui->closing && ui->cur)
		openurl(ui, text, paste->tab, 0);
	g_rc_box_release(ui);
	g_free(paste);
}

static void
copytext(Surf *ui, const char *text, int primary)
{
	GdkAtom atom;

	atom = primary ? GDK_SELECTION_PRIMARY : GDK_SELECTION_CLIPBOARD;
	gtk_clipboard_set_text(gtk_clipboard_get(atom), text, -1);
	message(ui, primary ? "Copied to primary selection" : "Copied");
}

static void
yank(Surf *ui, const char *arg)
{
	GUri *url;
	char *value, *addr;
	int primary;

	primary = !strcmp(arg, "-s") || g_str_has_suffix(arg, " -s");
	url = g_uri_parse(ui->cur->url, G_URI_FLAGS_ENCODED, NULL);
	addr = url ? g_uri_to_string_partial(url, G_URI_HIDE_USERINFO) :
	    g_strdup(ui->cur->url);
	if (g_str_has_prefix(arg, "title"))
		value = g_strdup(ui->cur->title);
	else if (g_str_has_prefix(arg, "domain") && url && g_uri_get_host(url))
		value = g_uri_join(G_URI_FLAGS_ENCODED, g_uri_get_scheme(url),
		    NULL, g_uri_get_host(url), g_uri_get_port(url), "", NULL, NULL);
	else if (g_str_has_prefix(arg, "inline"))
		value = g_strdup_printf("[%s](%s)", ui->cur->title, addr);
	else if (g_str_has_prefix(arg, "pretty-url"))
		value = g_uri_unescape_string(addr, NULL);
	else
		value = NULL;
	copytext(ui, value && g_utf8_validate(value, -1, NULL) ? value : addr,
	    primary);
	if (url)
		g_uri_unref(url);
	g_free(value);
	g_free(addr);
}

static void
navigate(Surf *ui, const char *arg)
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
		message(ui, "Unknown navigation");
		return;
	}
	script(ui, js);
	g_free(js);
}

static void
saveurl(Surf *ui, const char *url)
{
	cef_string_t addr;

	addr = utf16(url);
	ui->cur->host->start_download(ui->cur->host, &addr);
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
	Surf *owner;
	unsigned int epoch;
	int proton;
} Fill;

static int
mainfocus(Surf *ui)
{
	cef_frame_t *f;
	int ok;

	if (!ui->cur || ui->cur->closing || gtk_widget_get_visible(ui->entry) ||
	    !g_str_has_prefix(ui->cur->url, "https://"))
		return 0;
	f = ui->cur->browser->get_focused_frame(ui->cur->browser);
	if (!f)
		return 0;
	ok = f->is_main(f);
	DROP(f);
	return ok;
}

static void
literalkey(Surf *ui, const char *arg)
{
	cef_key_event_t ev = { 0 };
	cef_browser_host_t *h;
	gunichar ch;

	h = ui->cur->host;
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
	Surf *ui = fill->owner;
	GSubprocess *proc;
	char *line, *next, *out = NULL;
	size_t n;

	proc = G_SUBPROCESS(obj);
	if (!g_subprocess_communicate_utf8_finish(proc, res, &out, NULL, NULL) ||
	    !g_subprocess_get_successful(proc)) {
		message(ui, "Password helper cancelled or unavailable");
	} else if (out && ui == active && fill->epoch == ui->generation &&
	    mainfocus(ui)) {
		for (line = out; line && *line; line = next) {
			next = strchr(line, '\n');
			if (next)
				*next++ = '\0';
			n = strlen(line);
			if (fill->proton && g_str_has_prefix(line, "jseval -q "))
				script(ui, line + 10);
			else if (!fill->proton && g_str_has_prefix(line, "fake-key "))
				literalkey(ui, line + 9);
			else if (!strcmp(line, "mode-enter insert"))
				command(ui, "insert");
			wipe(line, n);
		}
	} else {
		message(ui, "Fill cancelled after page change");
	}
	if (out)
		wipe(out, strlen(out));
	g_free(out);
	g_rc_box_release(ui);
	g_free(fill);
}

static void
fillform(Surf *ui, int proton, int otp)
{
	GSubprocessLauncher *launcher;
	GSubprocess *proc;
	Fill *fill;
	char *path;

	if (!mainfocus(ui)) {
		message(ui, "Select an HTTPS page in the main frame");
		return;
	}
	path = proton ? g_build_filename(g_get_user_config_dir(), "qutebrowser",
	    "userscripts", "pp", NULL) :
	    g_strdup("/usr/share/qutebrowser/userscripts/qute-pass");
	launcher = g_subprocess_launcher_new(G_SUBPROCESS_FLAGS_STDOUT_PIPE |
	    G_SUBPROCESS_FLAGS_STDERR_SILENCE);
	g_subprocess_launcher_setenv(launcher, "QUTE_URL", ui->cur->url, TRUE);
	g_subprocess_launcher_setenv(launcher, "QUTE_FIFO", "/dev/stdout", TRUE);
	proc = g_subprocess_launcher_spawn(launcher, NULL, path,
	    otp ? "totp" : NULL, NULL);
	g_object_unref(launcher);
	g_free(path);
	if (!proc) {
		message(ui, "Cannot start password helper");
		return;
	}
	fill = g_new0(Fill, 1);
	fill->owner = g_rc_box_acquire(ui);
	fill->epoch = ++ui->generation;
	fill->proton = proton;
	g_subprocess_communicate_utf8_async(proc, NULL, NULL, filled, fill);
	g_object_unref(proc);
}

/* The navigation visitor runs on the browser UI thread. */
typedef struct {
	cef_navigation_entry_visitor_t visitor;
	int refs;
	int forward;
	int current;
	int where;
	Surf *owner;
	char *url;
} Navigation;

static void
navretain(cef_base_ref_counted_t *base)
{
	((Navigation *)base)->refs++;
}

static int
navrelease(cef_base_ref_counted_t *base)
{
	Navigation *nav = (Navigation *)base;

	if (--nav->refs)
		return 0;
	g_rc_box_release(nav->owner);
	g_free(nav->url);
	g_free(nav);
	return 1;
}

static int
navvisit(cef_navigation_entry_visitor_t *self, cef_navigation_entry_t *entry,
    int current, int index, int total)
{
	Navigation *nav = (Navigation *)self;
	cef_string_userfree_t value;
	int done;

	done = nav->forward ? nav->current : current;
	nav->current = current;
	if (!current && (!nav->forward || done)) {
		value = entry->get_url(entry);
		g_free(nav->url);
		nav->url = utf8(value);
		cef_string_userfree_free(value);
	}
	DROP(entry);
	if (done && nav->url && !nav->owner->closing)
		openurl(nav->owner, nav->url, nav->where, 0);
	return !done;
}

static void
navopen(Surf *ui, int forward, int where)
{
	Navigation *nav;
	cef_browser_host_t *host;

	nav = g_new0(Navigation, 1);
	nav->owner = g_rc_box_acquire(ui);
	nav->forward = forward;
	nav->where = where;
	nav->visitor.base = (cef_base_ref_counted_t)
	    BASE(cef_navigation_entry_visitor_t);
	nav->visitor.base.add_ref = navretain;
	nav->visitor.base.release = navrelease;
	nav->visitor.visit = navvisit;
	nav->refs = 1;
	host = ui->cur->host;
	host->get_navigation_entries(host, &nav->visitor, 0);
}

/* Only render a list in the blank tab created for this command. */
static void
listlink(void *data, const char *name, const char *url)
{
	GString *html = data;
	char *label, *link;

	if (!g_str_has_prefix(url, "https://") &&
	    !g_str_has_prefix(url, "http://") &&
	    !g_str_has_prefix(url, "file://"))
		return;
	label = g_markup_escape_text(name, -1);
	link = g_markup_escape_text(url, -1);
	g_string_append_printf(html,
	    "<tr><td>%s</td><td><a href=\"%s\">%s</a></td></tr>",
	    label, link, link);
	g_free(link);
	g_free(label);
}

static void
booklink(void *data, const char *url, const char *name)
{
	listlink(data, name, url);
}

static void
showmarks(cef_frame_t *frame, int jump)
{
	GString *html;
	char *encoded, *js;

	html = g_string_new("<h2>Quickmarks</h2><table>");
	marklist(NULL, listlink, html);
	g_string_append(html, "</table><h2 id='books'>Bookmarks</h2><table>");
	bookmarklist(NULL, booklink, html);
	g_string_append(html, "</table>");
	encoded = g_uri_escape_string(html->str, NULL, FALSE);
	g_string_free(html, TRUE);
	js = g_strdup_printf("document.title='Bookmarks';"
	    "document.documentElement.style.colorScheme='light dark';"
	    "document.body.innerHTML=decodeURIComponent('%s');%s",
	    encoded, jump ?
	    "document.getElementById('books').scrollIntoView()" : "");
	runjs(frame, js);
	g_free(encoded);
	g_free(js);
}

void
command(Surf *ui, const char *text)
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
	int where, related, primary;
	const char *target;

	if (quitting || ui->closing || !ui->cur || ui->cur->closing || !*text)
		return;
	if (strchr(":/?", *text)) {
		prompt(ui, text);
		return;
	}
	for (i = 0; i < G_N_ELEMENTS(scroll); i++)
		if (!strcmp(text, scroll[i].key)) {
			script(ui, scroll[i].cmd);
			return;
		}
	b = ui->cur->browser;
	h = ui->cur->host;
	cmd = g_strndup(text, strcspn(text, " "));
	arg = text + strlen(cmd);
	arg += strspn(arg, " ");
	target = openargs(arg, &where, &related);
#define IS(x) (!strcmp(cmd, x))
	if (IS("incog") || IS("tor") || IS("i2p")) {
		openwindow(ui, cmd, arg);
	} else if (private && (g_str_has_prefix(cmd, "quickmark-") ||
	    g_str_has_prefix(cmd, "bookmark-") || IS("history") ||
	    IS("go") || IS("ext") || IS("extensions") || IS("w") ||
	    IS("session-save") || IS("session-load") || IS("restart") ||
	    IS("window") || IS("theme") || IS("tab-give"))) {
		message(ui, "Unavailable in private windows");
	} else if (proxied && (IS("mpv") || IS("zotero") || IS("rss") ||
	    IS("hint-image") || IS("hint-download") || IS("hint-zotero"))) {
		message(ui, "External network actions are off in proxy windows");
	} else if (IS("window") || IS("open") || IS("o") || IS("tabnew") ||
	    IS("bookmark-load")) {
		if (IS("window"))
			where = NEWWINDOW;
		else if (IS("tabnew"))
			where = NEWTAB;
		openurl(ui, target, where, related);
	} else if (IS("history")) {
		newtab(ui, "chrome://history/", 0);
	} else if (IS("bookmark-list")) {
		newtab(ui, "about:blank", 0);
		ui->cur->marks = !strcmp(arg, "--jump") ? 2 : 1;
	} else if (IS("quickmark-load") || IS("go")) {
		s = markget(target);
		if (s)
			openurl(ui, s, where, related);
		else
			message(ui, "Quickmark not found");
		g_free(s);
	} else if (IS("quickmark-save") || IS("quickmark-del")) {
		if (markset(arg, IS("quickmark-del") ? NULL : ui->cur->url))
			message(ui, IS("quickmark-del") ? "Quickmark removed" :
			    "Quickmark saved");
		else
			message(ui, "Cannot update quickmark");
	} else if (IS("bookmark-add")) {
		message(ui, bookmark(ui->cur->url) ?
		    "Bookmark saved" : "Cannot bookmark");
	} else if (IS("ext") || IS("extensions")) {
		s = extcmd(arg);
		message(ui, s);
		g_free(s);
	} else if (where && (IS("back") || IS("forward"))) {
		navopen(ui, IS("forward"), where);
	} else if (IS("back")) {
		b->go_back(b);
	} else if (IS("forward")) {
		b->go_forward(b);
	} else if (IS("navigate")) {
		navigate(ui, arg);
	} else if (IS("download")) {
		saveurl(ui, ui->cur->url);
	} else if (IS("view-source")) {
		s = g_strconcat("view-source:", ui->cur->url, NULL);
		newtab(ui, s, 0);
		g_free(s);
	} else if (IS("reload") && strcmp(arg, "-f")) {
		b->reload(b);
	} else if (IS("reload!") || IS("reload")) {
		b->reload_ignore_cache(b);
	} else if (IS("stop")) {
		b->stop_load(b);
	} else if (IS("tab-next") || IS("tab-prev")) {
		tabpos(ui, IS("tab-next") ? "+" : "-", 0);
	} else if (IS("tab-give")) {
		Surf *dest = NULL;
		GList *p;
		gint64 number;

		if (*arg) {
			number = g_ascii_strtoll(arg, &end, 10);
			for (p = windows; !*end && p; p = p->next) {
				Surf *w = p->data;

				if (w->number == number && !w->closing)
					dest = w;
			}
		} else if (ui->pages->next) {
			dest = window(0);
		}
		if (dest && dest != ui) {
			newtab(dest, ui->cur->url, 0);
			gtk_window_present(GTK_WINDOW(dest->win));
			if (ui->pages->next)
				closetab(ui->cur);
			else
				closeone(ui);
		} else {
			message(ui, "Cannot move this tab to that window");
		}
	} else if (IS("tab-select")) {
		Tab *t;

		t = tabmatch(ui, arg);
		if (t && !t->closing) {
			gtk_window_present(GTK_WINDOW(t->owner->win));
			selecttab(t->owner, t);
		} else {
			message(ui, "No matching tab");
		}
	} else if (IS("tab-focus") || IS("tab-move")) {
		tabpos(ui, arg, IS("tab-move"));
	} else if (IS("tab-only")) {
		onlytab(ui);
	} else if (IS("tab-clone")) {
		newtab(ui, ui->cur->url, 0);
	} else if (IS("tab-pin")) {
		ui->cur->pinned = !ui->cur->pinned;
		checkpoint();
		tabpos(ui, ui->cur->pinned ? "start" : "end", 1);
		message(ui, ui->cur->pinned ? "Tab pinned" : "Tab unpinned");
	} else if (IS("home")) {
		load(ui, "about:blank", 0);
	} else if (IS("tab-mute")) {
		h->set_audio_muted(h, !h->is_audio_muted(h));
	} else if (IS("tab-close")) {
		if (ui->pages->next) {
			Tab *old;

			old = ui->cur;
			if (!strcmp(arg, "-o") && ui->pages->data != ui->cur)
				tabpos(ui, "-", 0);
			closetab(old);
		} else {
			closeone(ui);
		}
	} else if (IS("undo") && ui->lastclosed) {
		openurl(ui, ui->lastclosed, where ? where : NEWTAB, 0);
	} else if (IS("insert")) {
		ui->insert = 1;
		refresh(ui);
	} else if (IS("focus-input")) {
		script(ui, "(()=>{for(const e of document.querySelectorAll("
		    "'input:not([type=hidden]),textarea,[contenteditable]'))"
		    "if(e.offsetWidth&&!e.disabled&&!e.readOnly){"
		    "e.focus();break}})()");
	} else if (IS("passthrough")) {
		ui->passthrough = 1;
		refresh(ui);
	} else if (IS("search")) {
		find(ui, arg, 1, 0);
	} else if (IS("prev") || IS("next") ||
	    IS("search-next") || IS("search-prev")) {
		find(ui, ui->lastfind, IS("next") || IS("search-next") ?
		    ui->findforward : !ui->findforward, 1);
	} else if (IS("zoom") && *arg) {
		zoom = g_ascii_strtod(arg, &end);
		if ((!*end || !strcmp(end, "%")) && zoom >= 25 && zoom <= 500)
			h->set_zoom_level(h, log(zoom / 100) / log(1.2));
		else
			message(ui, "Zoom must be between 25% and 500%");
	} else if (IS("zoom-in") || IS("zoom-out") || IS("zoom-reset") ||
	    IS("zoom")) {
		zoom = h->get_zoom_level(h);
		h->set_zoom_level(h, IS("zoom-reset") || IS("zoom") ? 0 :
		    zoom + (IS("zoom-in") ? 1 : -1));
	} else if (IS("yank")) {
		yank(ui, arg);
	} else if (IS("paste")) {
		Paste *paste;

		paste = g_new(Paste, 1);
		paste->owner = g_rc_box_acquire(ui);
		paste->tab = where;
		primary = !strcmp(arg, "-s") || g_str_has_suffix(arg, " -s");
		gtk_clipboard_request_text(gtk_clipboard_get(primary ?
		    GDK_SELECTION_PRIMARY : GDK_SELECTION_CLIPBOARD),
		    pasted, paste);
	} else if (IS("print")) {
		h->print(h);
	} else if (IS("style-toggle")) {
		ui->styles = !ui->styles;
		b->reload(b);
	} else if ((IS("inspector") || IS("devtools")) && inspector) {
		info.size = sizeof(info);
		settings.size = sizeof(settings);
		h->show_dev_tools(h, &info, NULL, &settings, NULL);
	} else if (IS("pass") || IS("pp")) {
		fillform(ui, IS("pp"), !strcmp(arg, "totp"));
	} else if (IS("theme")) {
		setmode(ui, arg);
	} else if (IS("darkmode")) {
		darkmode(ui);
	} else if (IS("js") || IS("images")) {
		toggle(ui, IS("js"));
	} else if (IS("status-toggle") || IS("tabs-toggle") || IS("bars-toggle")) {
		checkpoint();
		if (!IS("tabs-toggle"))
			ui->showstatus = !ui->showstatus;
		if (!IS("status-toggle"))
			ui->showtabs = !ui->showtabs;
		hidepanel();
		gtk_widget_set_visible(ui->tabs, ui->showtabs);
		refresh(ui);
	} else if (IS("restart")) {
		if (*arg) {
			message(ui, "Expected :restart without arguments");
		} else if (!executable || access(executable, X_OK) < 0 ||
		    !g_file_test(executable, G_FILE_TEST_IS_REGULAR)) {
			message(ui, "Cannot find the Surf executable");
		} else {
			restarting = 1;
			closeall(ui);
		}
	} else if (IS("q") || IS("quit") || IS("wq") || IS("close")) {
		closeone(ui);
	} else if (IS("w") || IS("session-save") || IS("session-load")) {
		if (IS("session-load"))
			loadsession(ui, 0);
		else
			savesession(ui, 0);
	} else if (IS("hint") || g_str_has_prefix(cmd, "hint-")) {
		hint(ui, cmd, 0);
	} else if (!action(ui, text, ui->cur->url, ui->cur->title)) {
		message(ui, "Unknown command");
	}
#undef IS
	g_free(cmd);
}

static void
counted(Surf *ui, const char *cmd, int n)
{
	char *s;
	int pos, total;

	if (!n) {
		command(ui, cmd);
		return;
	}
	if (!strcmp(cmd, "top") || !strcmp(cmd, "bottom")) {
		s = g_strdup_printf("scrollTo(0,(document.scrollingElement."
		    "scrollHeight-innerHeight)*%d/100)", MIN(n, 100));
		script(ui, s);
		g_free(s);
	} else if (!strcmp(cmd, "tab-next") || !strcmp(cmd, "tab-prev")) {
		pos = g_list_index(ui->pages, ui->cur);
		total = g_list_length(ui->pages);
		n = (n % total) * (!strcmp(cmd, "tab-next") ? 1 : -1);
		pos = (pos + total + n) % total;
		selecttab(ui, g_list_nth_data(ui->pages, pos));
	} else if (!strcmp(cmd, ":tab-focus ") || !strcmp(cmd, ":tab-select ")) {
		s = g_strdup_printf("tab-focus %d", n);
		command(ui, s);
		g_free(s);
	} else if (!strcmp(cmd, "zoom")) {
		s = g_strdup_printf("zoom %d", n);
		command(ui, s);
		g_free(s);
	} else if (!strcmp(cmd, "down") || !strcmp(cmd, "up")) {
		s = g_strdup_printf("scrollBy(0,innerHeight*%d/10)",
		    !strcmp(cmd, "down") ? n : -n);
		script(ui, s);
		g_free(s);
	} else {
		command(ui, cmd);
	}
}

static void
endkeys(Surf *ui)
{
	if (ui->keytimer)
		g_source_remove(ui->keytimer);
	ui->keytimer = 0;
	if (ui->keyhint)
		gtk_widget_hide(ui->keyhint);
}

typedef struct {
	const char *prefix;
	GList *lines;
} KeyHint;

static void
keyline(void *data, const char *key, const char *cmd, int ctrl)
{
	KeyHint *hint = data;
	char *line;

	if (ctrl || !g_str_has_prefix(key, hint->prefix))
		return;
	line = g_markup_printf_escaped("%s<span foreground='%s'>%-3s</span> %s",
	    hint->prefix, dark ? "#91c8ff" : "#075eb5",
	    key + strlen(hint->prefix), cmd);
	hint->lines = g_list_insert_sorted(hint->lines, line,
	    (GCompareFunc)g_strcmp0);
}

static gboolean
showkeys(void *data)
{
	Surf *ui = data;
	KeyHint hint = { 0 };
	GtkWidget *label;
	GString *text;
	GList *p;
	GtkRequisition size;
	int x, y, height;

	ui->keytimer = 0;
	if (ui->closing || active != ui || !*ui->chord)
		return G_SOURCE_REMOVE;
	hint.prefix = ui->chord;
	keylist(keyline, &hint);
	if (!hint.lines)
		return G_SOURCE_REMOVE;
	text = g_string_new(NULL);
	for (p = hint.lines; p; p = p->next) {
		if (text->len)
			g_string_append_c(text, '\n');
		g_string_append(text, p->data);
	}
	g_list_free_full(hint.lines, g_free);
	if (!ui->keyhint) {
		ui->keyhint = gtk_window_new(GTK_WINDOW_POPUP);
		gtk_window_set_accept_focus(GTK_WINDOW(ui->keyhint), FALSE);
		gtk_window_set_transient_for(GTK_WINDOW(ui->keyhint),
		    GTK_WINDOW(ui->win));
		label = gtk_label_new(NULL);
		gtk_widget_set_name(label, "keyhint");
		gtk_container_add(GTK_CONTAINER(ui->keyhint), label);
		gtk_widget_show(label);
	}
	label = gtk_bin_get_child(GTK_BIN(ui->keyhint));
	gtk_label_set_markup(GTK_LABEL(label), text->str);
	g_string_free(text, TRUE);
	gtk_widget_get_preferred_size(label, NULL, &size);
	gdk_window_get_origin(gtk_widget_get_window(ui->win), &x, &y);
	height = gtk_widget_get_allocated_height(ui->win);
	if (gtk_widget_get_visible(ui->status))
		height -= gtk_widget_get_allocated_height(ui->status);
	gtk_window_resize(GTK_WINDOW(ui->keyhint), size.width, size.height);
	gtk_window_move(GTK_WINDOW(ui->keyhint), x,
	    y + MAX(0, height - size.height));
	gtk_widget_show(ui->keyhint);
	return G_SOURCE_REMOVE;
}

static gboolean
deactivated(GtkWidget *widget, GdkEventFocus *event, void *data)
{
	endkeys(data);
	return FALSE;
}

static int
handlekey(Surf *ui, const cef_key_event_t *ev)
{
	const char *cmd;
	KeySym key;
	size_t len;
	int ctrl, shift, n;

	if (!ui || ui->closing)
		return 0;
	if (ev->type == KEYEVENT_RAWKEYDOWN)
		endkeys(ui);
	active = ui;
	if (gtk_widget_get_visible(ui->entry))
		return 1;
	if (!ui->cur || kiosk || ev->type != KEYEVENT_RAWKEYDOWN)
		return 0;
	ctrl = !!(ev->modifiers & EVENTFLAG_CONTROL_DOWN);
	shift = !!(ev->modifiers & EVENTFLAG_SHIFT_DOWN);
	key = XkbKeycodeToKeysym(display, ev->native_key_code, 0, shift);
	if (ui->passthrough) {
		if (!shift || key != XK_Escape)
			return 0;
		ui->passthrough = 0;
		refresh(ui);
		return 1;
	}
	if (ctrl && key == XK_bracketleft)
		key = XK_Escape;
	if (ev->modifiers & EVENTFLAG_ALT_DOWN) {
		if (ctrl && key == XK_p) {
			command(ui, "print");
		} else if (key >= XK_1 && key <= XK_9) {
			ui->chord[0] = key;
			ui->chord[1] = '\0';
			tabpos(ui, key == XK_9 ? "-1" : ui->chord, 0);
		} else if (key == XK_m) {
			command(ui, "tab-mute");
		} else {
			return 0;
		}
		ui->chord[0] = ui->count = 0;
		return 1;
	}
	if (ctrl && shift && key == XK_ISO_Left_Tab)
		return 1;
	if (key == XK_F5 || (ctrl && (key == XK_Page_Up ||
	    key == XK_Page_Down || key == XK_Tab))) {
		ui->chord[0] = ui->count = 0;
		if (key == XK_F5)
			command(ui, ctrl ? "reload!" : "reload");
		else if (key == XK_Tab) {
			if (!shift)
				command(ui, "tab-focus last");
		}
		else
			command(ui, key == XK_Page_Up ? "tab-prev" : "tab-next");
		return 1;
	}
	if (ctrl && (key == XK_c) && !ev->focus_on_editable_field) {
		command(ui, "stop");
		return 1;
	}
	if (key == XK_Escape) {
		hidepanel();
		ui->chord[0] = ui->count = ui->insert = 0;
		if (ui->hinting)
			hint(ui, NULL, 27);
		else {
			script(ui, "document.activeElement?.blur()");
			find(ui, NULL, 0, 0);
			gtk_window_unfullscreen(GTK_WINDOW(ui->win));
		}
		refresh(ui);
		return 1;
	}
	if (ui->hinting && (key == XK_Return ||
	    (ctrl && (key == XK_r || key == XK_f || key == XK_b)))) {
		if (key == XK_Return) {
			hint(ui, NULL, 'a');
		} else {
			hint(ui, NULL, 27);
			hint(ui, key == XK_r ? "hint-rapid-bg" :
			    key == XK_b ? "hint-bg" : "hint", 0);
		}
		return 1;
	}
	if (key == XK_F11) {
		if (gdk_window_get_state(gtk_widget_get_window(ui->win)) &
		    GDK_WINDOW_STATE_FULLSCREEN)
			gtk_window_unfullscreen(GTK_WINDOW(ui->win));
		else
			gtk_window_fullscreen(GTK_WINDOW(ui->win));
		return 1;
	}
	if (key < 32 || key > 126 ||
	    (ev->modifiers & (EVENTFLAG_ALT_DOWN | EVENTFLAG_COMMAND_DOWN)))
		return 0;
	if (ui->hinting) {
		hint(ui, NULL, key);
		return 1;
	}
	if ((ui->insert || ev->focus_on_editable_field) && !ctrl)
		return 0;
	if (ctrl && ev->focus_on_editable_field && strchr("acvxzy", key))
		return 0;
	if (!ctrl && !ui->chord[0] && key >= XK_0 && key <= XK_9 &&
	    (ui->count || key != XK_0)) {
		ui->count = MIN(ui->count * 10 + (int)(key - XK_0), 9999);
		return 1;
	}
	len = ctrl ? 0 : strlen(ui->chord);
	if (len >= sizeof(ui->chord) - 1)
		len = 0;
	ui->chord[len++] = key;
	ui->chord[len] = '\0';
	cmd = binding(ui->chord, ctrl);
	n = ui->count;
	if (!cmd || *cmd)
		ui->chord[0] = ui->count = 0;
	if (cmd && *cmd)
		counted(ui, cmd, n);
	else if (cmd && !ctrl)
		ui->keytimer = g_timeout_add(500, showkeys, ui);
	return cmd != NULL;
}

static int
keyevent(cef_keyboard_handler_t *self, cef_browser_t *browser,
    const cef_key_event_t *ev, cef_event_handle_t event, int *shortcut)
{
	Tab *t;

	if (panelbrowser && browser->get_identifier(browser) ==
	    panelbrowser->get_identifier(panelbrowser)) {
		DROP(browser);
		if (ev->type == KEYEVENT_RAWKEYDOWN &&
		    ev->windows_key_code == 27) {
			panelfocus = 1;
			hidepanel();
			return 1;
		}
		return 0;
	}
	t = lookup(browser);
	DROP(browser);
	return t && t == t->owner->cur ? handlekey(t->owner, ev) : 0;
}

enum {
	CLICK = 1, IMAGE, DOWNLOAD, ZOTERO, TAB, BG, YANK, PRIMARY, FILL,
	FILLTAB, IMG, IMGTAB, SAVE, INPUT, WINHINT, HOVER, RAPIDBG, RAPIDWIN
};

static void
hintresult(cef_dev_tools_message_observer_t *self, cef_browser_t *browser,
    int id, int ok, const void *data, size_t size)
{
	Surf *ui;
	cef_dictionary_value_t *root, *result;
	cef_string_userfree_t value;
	cef_string_t key;
	cef_value_t *json;
	GSubprocess *proc;
	char *url, *escaped, *target;
	Tab *t;

	t = lookup(browser);
	DROP(browser);
	if (!t || !id || (id != t->pending && id != t->metrics))
		return;
	ui = t->owner;
	if (ui->closing || t != ui->cur)
		return;
	if (id == t->pending)
		t->pending = 0;
	if (!ok || !data || !(json = cef_parse_json_buffer(data, size,
	    JSON_PARSER_RFC)))
		return;
	root = json->get_dictionary(json);
	if (!root) {
		DROP(json);
		return;
	}
	if (id == t->metrics) {
		t->metrics = 0;
		if (gtk_widget_get_visible(ui->entry))
			positionresult(ui, root);
		DROP(root);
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
	    !g_str_has_prefix(url, "http://") &&
	    !(g_str_has_prefix(t->url, "file://") &&
	    g_str_has_prefix(url, "file://"))) {
		message(ui, "No web link selected");
	} else if (t->mode == IMAGE) {
		escaped = g_uri_escape_string(url, NULL, FALSE);
		target = g_strconcat("https://yandex.com/images/search?"
		    "rpt=imageview&url=", escaped, NULL);
		load(ui, target, 1);
		g_free(target);
		g_free(escaped);
	} else if (t->mode == YANK || t->mode == PRIMARY) {
		copytext(ui, url, t->mode == PRIMARY);
	} else if (t->mode == WINHINT || t->mode == RAPIDWIN) {
		openurl(ui, url, NEWWINDOW, 0);
		if (t->mode == RAPIDWIN)
			hint(ui, "hint-rapid-window", 0);
	} else if (t->mode == TAB || t->mode == BG || t->mode == IMGTAB ||
	    t->mode == RAPIDBG) {
		openurl(ui, url, t->mode == BG || t->mode == RAPIDBG ?
		    BACKGROUND : NEWTAB, 1);
		if (t->mode == RAPIDBG)
			hint(ui, "hint-rapid-bg", 0);
	} else if (t->mode == IMG) {
		load(ui, url, 0);
	} else if (t->mode == FILL || t->mode == FILLTAB) {
		target = g_strconcat(t->mode == FILL ? ":open " :
		    ":open -t -r ", url, NULL);
		prompt(ui, target);
		g_free(target);
	} else if (t->mode == SAVE) {
		saveurl(ui, url);
	} else if (t->mode == ZOTERO) {
		action(ui, "zotero-link", url, "");
	} else if (t->mode == DOWNLOAD) {
		proc = g_subprocess_new(G_SUBPROCESS_FLAGS_NONE, NULL,
		    "st", "-e", "yt-dlp", "--", url, NULL);
		if (proc)
			g_object_unref(proc);
		else
			message(ui, "Cannot start st and yt-dlp");
	}
	g_free(url);
}

static void
hint(Surf *ui, const char *mode, int key)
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
			"hint-save", "hint-input", "hint-window", "hint-hover",
			"hint-rapid-bg", "hint-rapid-window"
		};
		size_t i;

		for (i = 1; i < G_N_ELEMENTS(hintmodes); i++)
			if (!strcmp(mode, hintmodes[i]))
				break;
		if (i == G_N_ELEMENTS(hintmodes)) {
			message(ui, "Unknown hint mode");
			return;
		}
		ui->hinting = i;
		if (ui->hinting == CLICK || ui->hinting == HOVER)
			selector = "a[href],button,input,textarea,select,[role=button]";
		else if (ui->hinting == INPUT)
			selector = "input:not([type=hidden]),textarea,[contenteditable]";
		else if (ui->hinting == IMG || ui->hinting == IMGTAB ||
		    ui->hinting == IMAGE)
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
		script(ui, js);
		g_free(js);
		return;
	}
	js = g_strdup_printf("(()=>{let h=window.surfHints||[];"
	    "h.forEach(p=>p[1].remove());let a=h[%d]?.[0];"
	    "delete window.surfHints;if(!a)return '';"
	    "%s})()", key - 'a', ui->hinting == CLICK ?
	    "a.focus();a.click()" : ui->hinting == INPUT ? "a.focus()" :
	    ui->hinting == HOVER ? "a.dispatchEvent(new MouseEvent("
	    "'mouseover',{bubbles:true,view:window}))" :
	    "return a.currentSrc||a.href||''");
	if (ui->hinting == CLICK || ui->hinting == INPUT ||
	    ui->hinting == HOVER || key == 27) {
		script(ui, js);
	} else {
		host = ui->cur->host;
		if (!ui->cur->registration)
			ui->cur->registration =
			    host->add_dev_tools_message_observer(host,
			    &observer);
		method = utf16("Runtime.evaluate");
		name = utf16("expression");
		code = utf16(js);
		args = cef_dictionary_value_create();
		args->set_string(args, &name, &code);
		ui->cur->mode = ui->hinting;
		ui->cur->pending = host->execute_dev_tools_method(host, 0,
		    &method, args);
		cef_string_clear(&code);
		cef_string_clear(&name);
		cef_string_clear(&method);
	}
	g_free(js);
	ui->hinting = 0;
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

typedef struct {
	Surf *owner;
	char *url;
} Open;

static gboolean
opentab(void *data)
{
	Open *o = data;

	newtab(o->owner, o->url, 0);
	g_rc_box_release(o->owner);
	g_free(o->url);
	g_free(o);
	return G_SOURCE_REMOVE;
}

static void
queueopen(Surf *ui, char *url)
{
	Open *o;

	if (!ui || ui->closing) {
		g_free(url);
		return;
	}
	o = g_new(Open, 1);
	o->owner = g_rc_box_acquire(ui);
	o->url = url;
	g_idle_add(opentab, o);
}

static int
popup(cef_life_span_handler_t *self, cef_browser_t *b, cef_frame_t *f,
    int id, const cef_string_t *url, const cef_string_t *name,
    cef_window_open_disposition_t disposition, int gesture,
    const cef_popup_features_t *features, cef_window_info_t *info,
    cef_client_t **cl, cef_browser_settings_t *settings,
    cef_dictionary_value_t **extra, int *nojsaccess)
{
	Tab *t;

	t = lookup(b);
	DROP(b);
	DROP(f);
	if (gesture && url && url->length)
		queueopen(t ? t->owner : panelowner, utf8(url));
	return 1;
}

static GdkFilterReturn
property(GdkXEvent *ev, GdkEvent *event, void *data)
{
	Surf *ui = data;
	XEvent *x = ev;
	Atom atom, type;
	unsigned long n, left;
	unsigned char *s = NULL;
	int fmt;

	if (!ui->cur || x->type != PropertyNotify ||
	    x->xproperty.state != PropertyNewValue)
		return GDK_FILTER_CONTINUE;
	atom = x->xproperty.atom;
	if (atom != go && atom != searchprop)
		return GDK_FILTER_CONTINUE;
	if (XGetWindowProperty(display, ui->xid, atom, 0, 16384, True,
	    AnyPropertyType, &type, &fmt, &n, &left, &s) == Success &&
	    s && !left && fmt == 8 && g_utf8_validate((char *)s, n, NULL)) {
		if (atom == go)
			load(ui, (char *)s, 0);
		else
			find(ui, (char *)s, 1, 0);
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
	Surf *ui = data;
	cef_key_event_t ev = { 0 };

	if (!ui->cur || panelowner == ui)
		return FALSE;
	if (gtk_widget_get_visible(ui->entry))
		return forwardkey(w, event, ui);
	ev.type = KEYEVENT_RAWKEYDOWN;
	ev.native_key_code = event->hardware_keycode;
	if (event->state & GDK_CONTROL_MASK)
		ev.modifiers |= EVENTFLAG_CONTROL_DOWN;
	if (event->state & GDK_SHIFT_MASK)
		ev.modifiers |= EVENTFLAG_SHIFT_DOWN;
	if (event->state & GDK_MOD1_MASK)
		ev.modifiers |= EVENTFLAG_ALT_DOWN;
	return handlekey(ui, &ev);
}

static gboolean
deleted(GtkWidget *w, GdkEvent *event, void *data)
{
	closeone(data);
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

static gboolean
activated(GtkWidget *w, GdkEventFocus *ev, void *data)
{
	Surf *ui = data;

	if (!ui->closing) {
		if (active != ui)
			checkpoint();
		active = ui;
		if (gtk_widget_get_visible(ui->entry))
			entryfocus(ui);
	}
	return FALSE;
}

static Surf *
window(Window embed)
{
	Surf *ui;
	GdkWindow *w;
	GtkWidget *box, *line;
	static int number;

	ui = g_rc_box_new0(Surf);
	ui->number = number++;
	windows = g_list_append(windows, ui);
	active = ui;
	ui->showtabs = !kiosk;
	ui->styles = defstyles;
	ui->forced = ui->showstatus = !!private;
	ui->win = embed ? gtk_plug_new(embed) :
	    gtk_window_new(GTK_WINDOW_TOPLEVEL);
	gtk_window_set_default_size(GTK_WINDOW(ui->win), 800, 600);
	display = GDK_DISPLAY_XDISPLAY(gdk_display_get_default());
	gtk_widget_set_visual(ui->win, gdk_x11_screen_lookup_visual(
	    gtk_widget_get_screen(ui->win), XVisualIDFromVisual(
	    DefaultVisual(display, DefaultScreen(display)))));
	g_signal_connect(ui->win, "focus-in-event", G_CALLBACK(activated), ui);
	g_signal_connect(ui->win, "focus-out-event",
	    G_CALLBACK(deactivated), ui);
	g_signal_connect(ui->win, "delete-event", G_CALLBACK(deleted), ui);
	g_signal_connect(ui->win, "key-press-event", G_CALLBACK(stripkey), ui);
	gtk_widget_add_events(ui->win, GDK_BUTTON_PRESS_MASK);
	g_signal_connect(ui->win, "button-press-event",
	    G_CALLBACK(blankclick), ui);
	box = gtk_box_new(GTK_ORIENTATION_VERTICAL, 0);
	gtk_container_add(GTK_CONTAINER(ui->win), box);
	topbar(ui, box);
	ui->stack = gtk_stack_new();
	gtk_box_pack_start(GTK_BOX(box), ui->stack, TRUE, TRUE, 0);
	ui->status = label(box);
	ui->menu = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 0);
	gtk_box_pack_start(GTK_BOX(box), ui->menu, FALSE, FALSE, 0);
	ui->choices = g_array_new(FALSE, FALSE, sizeof(Choice));
	g_array_set_clear_func(ui->choices, freechoice);
	ui->list = gtk_drawing_area_new();
	gtk_widget_add_events(ui->list, GDK_BUTTON_PRESS_MASK |
	    GDK_SCROLL_MASK | GDK_SMOOTH_SCROLL_MASK);
	gtk_box_pack_start(GTK_BOX(ui->menu), ui->list, TRUE, TRUE, 0);
	gtk_widget_show(ui->list);
	ui->scroll = gtk_adjustment_new(0, 0, 1, 1, 1, 1);
	ui->scrollbar = gtk_scrollbar_new(GTK_ORIENTATION_VERTICAL, ui->scroll);
	gtk_box_pack_end(GTK_BOX(ui->menu), ui->scrollbar, FALSE, FALSE, 0);
	g_signal_connect_swapped(ui->scroll, "value-changed",
	    G_CALLBACK(gtk_widget_queue_draw), ui->list);
	g_signal_connect(ui->list, "draw", G_CALLBACK(drawmenu), ui);
	g_signal_connect(ui->list, "scroll-event", G_CALLBACK(scrollmenu), ui);
	g_signal_connect(ui->list, "button-press-event",
	    G_CALLBACK(clickmenu), ui);
	ui->bar = gtk_event_box_new();
	gtk_widget_add_events(ui->bar,
	    GDK_KEY_PRESS_MASK | GDK_KEY_RELEASE_MASK);
	g_signal_connect(ui->bar, "key-press-event", G_CALLBACK(forwardkey), ui);
	gtk_box_pack_start(GTK_BOX(box), ui->bar, FALSE, FALSE, 0);
	line = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 0);
	gtk_container_add(GTK_CONTAINER(ui->bar), line);
	ui->entry = gtk_entry_new();
	gtk_box_pack_start(GTK_BOX(line), ui->entry, TRUE, TRUE, 0);
	ui->context = label(line);
	gtk_widget_set_name(ui->context, "context");
	gtk_label_set_ellipsize(GTK_LABEL(ui->context), PANGO_ELLIPSIZE_MIDDLE);

	g_signal_connect(ui->entry, "key-press-event", G_CALLBACK(editkey), ui);
	g_signal_connect(ui->entry, "changed", G_CALLBACK(changed), ui);
	g_signal_connect(ui->win, "size-allocate", G_CALLBACK(resizemenu), ui);
	watchtheme(ui);
	gtk_widget_show(ui->stack);
	gtk_widget_show(box);
	gtk_widget_show(ui->win);
	w = gtk_widget_get_window(ui->win);
	ui->xid = GDK_WINDOW_XID(w);
	display = GDK_WINDOW_XDISPLAY(w);
	uri = XInternAtom(display, "_SURF_URI", False);
	go = XInternAtom(display, "_SURF_GO", False);
	searchprop = XInternAtom(display, "_SURF_FIND", False);
	gdk_window_set_events(w, gdk_window_get_events(w) | GDK_PROPERTY_CHANGE_MASK);
	gdk_window_add_filter(w, property, ui);
	return ui;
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
	Surf *ui;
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
	ui = t->owner;
	if (!strcmp(t->url, "about:blank")) {
		blank(frame);
		if (t->marks && !private)
			showmarks(frame, t->marks == 2);
	}
	parsed = g_uri_parse(t->url, G_URI_FLAGS_ENCODED, NULL);
	if (!parsed)
		goto done;
	host = g_uri_get_host(parsed);
	if (host && (!strcmp(g_uri_get_scheme(parsed), "https") ||
	    !strcmp(g_uri_get_scheme(parsed), "http"))) {
		if (private) {
			if (ui->styles && ui->sheet)
				runjs(frame, ui->sheet);
			goto done;
		}
		if (statuscode >= 200 && statuscode < 400)
			history(t);
		inject(frame, scriptfile, 0);
		if (ui->styles && ui->sheet)
			runjs(frame, ui->sheet);
		if (stylefile && ui->styles)
			inject(frame, stylefile, 1);
		for (i = 0; ui->styles && !stylefile &&
		    i < G_N_ELEMENTS(sites); i++) {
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
}

static void
openwindow(Surf *ui, const char *mode, const char *text)
{
	GSubprocess *p;
	char *url;

	url = resolve(text);
	if (!g_str_has_prefix(url, "https://") &&
	    !g_str_has_prefix(url, "http://") && strcmp(url, "about:blank")) {
		message(ui, "Expected a web address or search");
		g_free(url);
		return;
	}
	p = executable ? g_subprocess_new(G_SUBPROCESS_FLAGS_NONE, NULL,
	    executable, "-P", mode, "--", url, NULL) : NULL;
	if (p)
		g_object_unref(p);
	else
		message(ui, "Cannot start private Surf");
	g_free(url);
}

static int
relaunch(cef_browser_process_handler_t *self, cef_command_line_t *cmd,
    const cef_string_t *cwd)
{
	Surf *ui = active;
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
	if (ui && !ui->closing) {
		load(ui, url, 1);
		gtk_window_present(GTK_WINDOW(ui->win));
	}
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
	Surf *ui;
	cef_main_args_t args = { argc, argv };
	cef_settings_t settings = { 0 };
	Window embed = 0;
	const char *hash;
	char *dir, *end;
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
		case 'm': case 'M': defstyles = c == 'M'; break;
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
	dir = g_build_filename(g_get_user_config_dir(), "surf", NULL);
	if (!private) {
		char *state;

		if (g_mkdir_with_parents(dir, 0700) < 0)
			err(1, "%s", dir);
		sessionfile = g_build_filename(dir, "session", NULL);
		livefile = g_build_filename(dir, "session.live", NULL);
		modefile = g_build_filename(dir, "appearance", NULL);
		if (g_file_get_contents(modefile, &state, NULL, NULL)) {
			thememode = readmode(g_strstrip(state));
			g_free(state);
		}
	}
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
	ui = window(embed);
	commandfile(0);
	if (printid) {
		printf("%lu\n", ui->xid);
		fflush(stdout);
	}
	if (private)
		gtk_widget_show(ui->status);
	if (full)
		gtk_window_fullscreen(GTK_WINDOW(ui->win));
	if (!private)
		windowflags(ui, getenv("SURF_RESTART"));
	unsetenv("SURF_RESTART");
	client.get_life_span_handler = getlife;
	client.get_load_handler = getloads;
	loads.on_load_end = loaded;
	client.get_request_handler = getrequests;
	requests.get_resource_request_handler = resource;
	client.get_display_handler = getscreen;
	client.get_keyboard_handler = getkeyboard;
	client.get_focus_handler = getfocushandler;
	focushandler.on_set_focus = setfocus;
	focushandler.on_got_focus = gotfocus;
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
	loadsession(ui, 1);
	if (!ui->cur || (firsturi < argc && *argv[firsturi]))
		load(active, argv[firsturi], 1);
	cef_run_message_loop();
	stopbuttons();
	chromerestore(1);
	restorejs();
	cef_shutdown();
	if (restarting) {
		/* Chromium leaves resource files and event pipes open. */
		if (g_fdwalk_set_cloexec(3) < 0)
			err(1, "cannot prepare Surf restart");
		/* Leave out the start URL so Surf restores the session. */
		argv[firsturi] = NULL;
		execv(executable, argv);
		err(1, "cannot restart %s", executable);
	}
	g_free(livefile);
	g_free(sessionfile);
	g_free(modefile);
	g_free(executable);
	g_free(addonpaths);
	g_strfreev(argv);
	if (blocked)
		g_hash_table_unref(blocked);
	g_clear_pointer(&visits, g_array_unref);
	return 0;
}
