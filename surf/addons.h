/* See LICENSE. Metadata for a loaded Chromium extension. */
#ifndef __SAFE_C__
#define __null_terminated
#define _Owned
#define _Nullable
#endif
typedef struct {
	char *__null_terminated _Owned name;
	char *__null_terminated _Owned _Nullable icon;
	char *__null_terminated _Owned _Nullable popup;
	char *__null_terminated _Owned _Nullable options;
	char *__null_terminated _Owned details;
} Addon;

#ifdef __SAFE_C__
__unsafe Addon *_Owned _Nullable addonread(const char *path,
    const char *_Nullable id);
__unsafe void addonfree(void *_Owned data);
#else
Addon *addonread(const char *path, const char *id);
void addonfree(void *data);
#endif
