/* MIT. Surf page actions and browser callbacks. */
typedef struct Surf Surf;

int action(Surf *ui, const char *text, const char *url, const char *title);
#ifndef __SAFE_C__
const char *pinprogram(void);
#define __unsafe
#else
__unsafe const char *_Static pinprogram(void);
#endif
__unsafe int samestyle(Surf *ui, const char *name);
__unsafe void setstyle(Surf *ui, const char *name, const char *js);
__unsafe void command(Surf *ui, const char *text);
__unsafe void message(Surf *ui, const char *text);
__unsafe void script(Surf *ui, const char *js);
__unsafe void source(Surf *ui, void (*callback)(const char *html, void *data),
    void *data);
