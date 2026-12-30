/* See LICENSE. Resolve normal-mode chords before dispatch to GTK or CEF. */
#include <stddef.h>
#include <string.h>

#include "keys.h"

#define LENGTH(a) (sizeof(a) / sizeof((a)[0]))

typedef struct {
	const char *_Static key;
	const char *_Static cmd;
} Key;

#include "config.h"

const char *_Static _Nullable
binding(const char *chord, int ctrl)
{
	const Key *list;
	size_t i, n, len;
	int partial = 0;

	len = strlen(chord);
	list = ctrl ? ctrlkeys : keys;
	n = ctrl ? LENGTH(ctrlkeys) : LENGTH(keys);
	for (i = 0; i < n; i++) {
		if (!strcmp(list[i].key, chord))
			return list[i].cmd;
		if (!strncmp(list[i].key, chord, len))
			partial = 1;
	}
	if (partial)
		return "";
	return NULL;
}

void
keylist(void (*emit)(void *, const char *, const char *, int), void *data)
{
	size_t i;

	for (i = 0; i < LENGTH(keys); i++)
		emit(data, keys[i].key, keys[i].cmd, 0);
	for (i = 0; i < LENGTH(ctrlkeys); i++)
		emit(data, ctrlkeys[i].key, ctrlkeys[i].cmd, 1);
}
