/* MIT. Surf page actions and browser callbacks. */
int action(const char *text, const char *url, const char *title);
#ifndef __SAFE_C__
#define __unsafe
#endif
__unsafe void command(const char *text);
__unsafe void message(const char *text);
__unsafe void script(const char *js);
__unsafe void source(void (*callback)(const char *html, void *data), void *data);
