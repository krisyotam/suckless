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
	assert(!strcmp(binding("o", 0), ":open "));
	assert(!strcmp(binding("O", 0), ":open -t "));
	assert(!strcmp(binding("t", 0), ":open -t "));
	assert(!strcmp(binding("xo", 0), ":open -b "));
	assert(!strcmp(binding("wo", 0), ":open -w "));
	assert(!strcmp(binding("gO", 0), ":open-current -t -r"));
	assert(!strcmp(binding("xO", 0), ":open-current -b -r"));
	assert(!strcmp(binding("wO", 0), ":open-current -w"));
	assert(!strcmp(binding("wb", 0), ":quickmark-load -w "));
	assert(!strcmp(binding("wB", 0), ":bookmark-load -w "));
	assert(!strcmp(binding("gt", 0), ":tab-select "));
	assert(!strcmp(binding("T", 0), ":tab-focus "));
	assert(!strcmp(binding("b", 0), "back"));
	assert(!strcmp(binding("F", 0), "tab-prev"));
	assert(!strcmp(binding("J", 0), "tab-next"));
	assert(!binding("K", 0));
	assert(!binding("unbound", 0));
	return 0;
}
