/* MIT. Surf page actions and browser callbacks. */
int action(const char *text, const char *url, const char *title);
#ifndef __SAFE_C__
const char *pinprogram(void);
#define __unsafe
#else
__unsafe const char *_Static pinprogram(void);
#endif
__unsafe int samestyle(const char *name);
__unsafe void setstyle(const char *name, const char *js);
__unsafe void command(const char *text);
__unsafe void message(const char *text);
__unsafe void script(const char *js);
__unsafe void source(void (*callback)(const char *html, void *data), void *data);
