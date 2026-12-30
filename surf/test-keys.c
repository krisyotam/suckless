/* See LICENSE. Check that key sequences remain reachable. */
#include <assert.h>
#include <stddef.h>
#include <string.h>

#include "keys.h"

typedef struct {
	const char *key;
	const char *cmd;
} Key;

#include "config.h"

static void
check(const Key *list, size_t n, int ctrl)
{
	char seq[8];
	size_t i, len;
	const char *cmd;

	for (i = 0; i < n; i++) {
		len = strlen(list[i].key);
		assert(len && len < sizeof(seq));
		memcpy(seq, list[i].key, len + 1);
		cmd = binding(seq, ctrl);
		assert(cmd && !strcmp(cmd, list[i].cmd));
		while (--len) {
			seq[len] = 0;
			cmd = binding(seq, ctrl);
			assert(cmd && !*cmd);
		}
	}
}

int
main(void)
{
	check(keys, sizeof(keys) / sizeof(keys[0]), 0);
	check(ctrlkeys, sizeof(ctrlkeys) / sizeof(ctrlkeys[0]), 1);
	assert(!strcmp(binding("n", 1), "window"));
	assert(!strcmp(binding("N", 1), "incog"));
	assert(!strcmp(binding("n", 0), "search-next"));
	assert(!binding("unbound", 0));
	return 0;
}
